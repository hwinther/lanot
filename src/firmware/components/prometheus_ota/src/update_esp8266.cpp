// Updates on ESP8266_RTOS_SDK, the counterpart of update_idf.cpp and confirm.cpp: a signed image over plain HTTP, and going
// back to the previous image without help from the bootloader. What decides is in signed_update.cpp and trial.cpp; this
// has the sockets, the flash and NVS.
//
// The image runs from the slot that is in use. Nothing here writes to that slot.
#include <fcntl.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <memory>
#include <new>

#include "crypto_mbedtls2.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lanot/lanot_ota.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "prometheus_ota/board.hpp"
#include "prometheus_ota/confirm.hpp"
#include "prometheus_ota/signed_update.hpp"
#include "prometheus_ota/trial.hpp"
#include "prometheus_ota/update_esp8266.hpp"
#include "prometheus_ota/update_rules.hpp"
#include "prometheus_ota/update_source.hpp"
#include "sdkconfig.h"

// The keys come from the CMake option LANOT_OTA_PUBLIC_KEY, see CMakeLists.txt
#ifndef LANOT_OTA_PUBLIC_KEYS
#define LANOT_OTA_PUBLIC_KEYS ""
#endif
static_assert(sizeof CONFIG_LANOT_OTA_PUBLIC_KEYS == 1,
              "CONFIG_LANOT_OTA_PUBLIC_KEYS is for the other chips. Here it is -DLANOT_OTA_PUBLIC_KEY=<file>");

namespace prometheus::ota {

namespace {

constexpr char kTag[] = "ota";
constexpr char kNamespace[] = "lanot_ota";
constexpr char kTrialKey[] = "trial";  // blob, a TrialRecord. Not there in normal operation

// At the priority of the idle task, which then gets its share: checking a signature computes for a long time, and the
// watchdog resets the chip when the idle task does not run.
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY;
constexpr int kNetworkTimeoutS = 10;
constexpr uint32_t kRestartDelayMs = 2000;  // to let someone at the console see that it worked
constexpr int kServerStops = 40;            // times half a second; as many again before the device restarts
constexpr int kServerStarts = 10;           // a second apart

constexpr PublicKeys kKeys = PublicKeys::parse(LANOT_OTA_PUBLIC_KEYS);
static_assert(kKeys.valid(), "LANOT_OTA_PUBLIC_KEY: this is not what tools/ota_image.py public-key prints");
constexpr bool kEnabled = kKeys.size() > 0;

constexpr SourceRules kSourceRules = {Scheme::kHttp, CONFIG_IDF_TARGET, kBoardRecord.name};
UpdateSource g_source(kSourceRules);
Servers g_servers = {};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_on_trial{false};
std::atomic<bool> g_tried{false};
std::atomic<uint32_t> g_last_end{0};  // in ticks, when g_tried
lanot_ota_status_t g_status;          // in a critical section

uint32_t uptime() { return xTaskGetTickCount() / configTICK_RATE_HZ; }

void set_state(lanot_ota_state_t state, int percent) {
  portENTER_CRITICAL();
  g_status.state = state;
  g_status.percent = percent;
  portEXIT_CRITICAL();
}

void set_error(const char* text) {
  char error[LANOT_OTA_ERROR_SIZE] = {};
  strncpy(error, text, sizeof error - 1);
  portENTER_CRITICAL();
  memcpy(g_status.error, error, sizeof error);
  portEXIT_CRITICAL();
}

void set_version(const char* version) {
  char text[LANOT_OTA_VERSION_SIZE] = {};
  copy_version(text, version);
  portENTER_CRITICAL();
  memcpy(g_status.version, text, sizeof text);
  portEXIT_CRITICAL();
}

// --- The record of a trial, in NVS ---

esp_err_t load_trial(TrialRecord& record) {
  nvs_handle_t nvs = 0;
  esp_err_t error = nvs_open(kNamespace, NVS_READONLY, &nvs);
  if (error != ESP_OK) return error;
  size_t size = sizeof record;
  error = nvs_get_blob(nvs, kTrialKey, &record, &size);
  nvs_close(nvs);
  return error == ESP_OK && size != sizeof record ? ESP_ERR_INVALID_SIZE : error;
}

// Removes it without a `record`.
esp_err_t store_trial(const TrialRecord* record) {
  nvs_handle_t nvs = 0;
  esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
  if (error != ESP_OK) return error;
  error = record != nullptr ? nvs_set_blob(nvs, kTrialKey, record, sizeof *record) : nvs_erase_key(nvs, kTrialKey);
  if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
  if (error == ESP_OK) error = nvs_commit(nvs);
  nvs_close(nvs);
  return error;
}

// --- What an update needs from the chip ---

class SocketConnection final : public Connection {
 public:
  ~SocketConnection() { close(); }

  bool open(const char* host, uint16_t port) override {
    close();
    addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &found) != 0 || found == nullptr) return false;
    sockaddr_in address = {};
    memcpy(&address, found->ai_addr, sizeof address);
    freeaddrinfo(found);
    address.sin_port = htons(port);

    fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return false;
    timeval timeout = {};
    timeout.tv_sec = kNetworkTimeoutS;
    setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    // A blocking connect() waits for much longer than that
    fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
    if (connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
      if (errno != EINPROGRESS) return false;
      fd_set writable;
      FD_ZERO(&writable);
      FD_SET(fd_, &writable);
      if (select(fd_ + 1, nullptr, &writable, nullptr, &timeout) != 1) return false;
      int error = 0;
      socklen_t size = sizeof error;
      if (getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0) return false;
    }
    return fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL, 0) & ~O_NONBLOCK) == 0;
  }

  bool send(const char* data, size_t length) override {
    while (length > 0) {
      const int count = ::send(fd_, data, length, 0);
      if (count <= 0) return false;
      data += count;
      length -= static_cast<size_t>(count);
    }
    return true;
  }

  int receive(void* buffer, size_t size) override { return recv(fd_, buffer, size, 0); }

  void close() override {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
  }

 private:
  int fd_ = -1;
};

class PartitionSlot final : public Slot {
 public:
  explicit PartitionSlot(const esp_partition_t* partition) : partition_(partition) {}
  size_t size() override { return partition_->size; }
  bool erase_sector(size_t offset) override {
    return esp_partition_erase_range(partition_, offset, kSector) == ESP_OK;
  }
  bool write(size_t offset, const void* data, size_t length) override {
    return esp_partition_write(partition_, offset, data, length) == ESP_OK;
  }
  bool read(size_t offset, void* buffer, size_t length) override {
    return esp_partition_read(partition_, offset, buffer, length) == ESP_OK;
  }

 private:
  const esp_partition_t* partition_;
};

class DeviceEvents final : public UpdateEvents {
 public:
  uint32_t seconds() override { return uptime(); }
  void state(lanot_ota_state_t state, int percent) override { set_state(state, percent); }
  void offered(const char* version) override { set_version(version); }
  bool before_writing() override {
    ESP_LOGW(kTag, "stopping the servers to fetch the image");
    if (g_servers.stop == nullptr) return true;
    paused = true;
    for (int i = 0; i < kServerStops; ++i) {
      if (stop_servers()) return true;
    }
    return false;
  }
  // Asked each time, because servers that are just starting forget an earlier request.
  bool stop_servers() {
    if (g_servers.stopped(g_servers.ctx)) return true;
    g_servers.stop(g_servers.ctx);
    vTaskDelay(pdMS_TO_TICKS(500));
    return g_servers.stopped(g_servers.ctx);
  }

  bool paused = false;
};

// The new image is in the slot and has been checked. Returns nullptr when it is the one to start next.
const char* start_next(const esp_partition_t* slot, const char* running) {
  char version[LANOT_OTA_VERSION_SIZE];
  portENTER_CRITICAL();
  memcpy(version, g_status.version, sizeof version);
  portEXIT_CRITICAL();
  // The record first: if the power goes between the two, the old image starts and finds that the update did not work
  const TrialRecord record = new_trial(slot->address, version, running);
  const char* problem = nullptr;
  if (store_trial(&record) != ESP_OK) {
    problem = "cannot store that the image is on trial";
  } else if (esp_ota_set_boot_partition(slot) != ESP_OK) {
    problem = "the bootloader would not start the image";
  }
  if (problem == nullptr) return nullptr;
  store_trial(nullptr);
  esp_partition_erase_range(slot, 0, Slot::kSector);
  return problem;
}

void bring_back_servers(DeviceEvents& events) {
  if (!events.paused) return;
  // Never two of them. They are still there if this is why the update failed
  bool stopped = false;
  for (int i = 0; i < kServerStops && !stopped; ++i) stopped = events.stop_servers();
  for (int i = 0; i < kServerStarts && stopped; ++i) {
    if (g_servers.start(g_servers.ctx)) return;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
  ESP_LOGE(kTag, "the servers do not start again, restarting");
  esp_restart();
}

void log_use(const char* what) {
  ESP_LOGI(kTag, "%s: %u bytes of stack never used, data memory free %u, lowest %u", what,
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)), heap_caps_get_free_size(MALLOC_CAP_8BIT),
           heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

void update_task(void*) {
  {
    DeviceEvents events;
    char error[LANOT_OTA_ERROR_SIZE] = {};
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (slot == nullptr || slot == esp_ota_get_running_partition()) {
      strcpy(error, "no slot to install into");
    } else {
      const esp_app_desc_t* running = esp_ota_get_app_description();
      SocketConnection connection;
      PartitionSlot target(slot);
      MbedtlsCrypto crypto;
      const std::unique_ptr<SignedUpdate> update(
          new (std::nothrow) SignedUpdate(connection, target, crypto, events, kKeys));
      const ReleaseInfo release = {running->project_name, running->version, kBoardRecord.name};
      const char* reason = update == nullptr ? "out of memory" : update->run(g_source.url(), release);
      if (reason == nullptr) reason = start_next(slot, running->version);
      if (reason != nullptr) strncpy(error, reason, sizeof error - 1);  // it may be inside `update`
    }
    log_use("update");
    if (error[0] == '\0') {
      ESP_LOGW(kTag, "update installed, restarting");
      set_state(LANOT_OTA_RESTARTING, 100);
      vTaskDelay(pdMS_TO_TICKS(kRestartDelayMs));
      esp_restart();
    }
    ESP_LOGE(kTag, "no update: %s", error);
    set_error(error);
    set_state(LANOT_OTA_IDLE, 0);
    bring_back_servers(events);
  }
  g_last_end = xTaskGetTickCount();
  g_tried = true;
  g_busy = false;
  vTaskDelete(nullptr);
}

// On the serial console only, see ota_source() in ota_commands.c.
void log_source() {
  if (g_source.url()[0] == '\0') {
    ESP_LOGW(kTag, "there is no address to get updates from");
  } else {
    ESP_LOGI(kTag, "updates come from %s, which is %s", g_source.url(), g_source.describe());
  }
}

}  // namespace

void start_source() {
  if (!g_source.begin(nvs_source_store())) ESP_LOGE(kTag, "the stored address cannot be used by this firmware");
  log_source();
}

void set_servers(const Servers& servers) { g_servers = servers; }

void start_trial() {
  if (kEnabled) {
    ESP_LOGI(kTag, "updates over the network have to be signed, %u key(s)", static_cast<unsigned>(kKeys.size()));
  } else {
    ESP_LOGW(kTag, "updates over the network are off: this image has no public key");
    set_error("off, this image has no public key");
  }

  TrialRecord record;
  if (load_trial(record) != ESP_OK) return;  // as good as always: there is none
  const esp_partition_t* running = esp_ota_get_running_partition();
  switch (next_step(record, running->address, esp_ota_get_app_description()->version)) {
    case TrialStep::kTrial:
      if (store_trial(&record) == ESP_OK) {
        ESP_LOGW(kTag, "new image on trial, start %u of %u", record.starts, kTrialStarts);
        g_on_trial = true;
        return;
      }
      ESP_LOGE(kTag, "cannot count the starts of this image");
      break;
    case TrialStep::kGoBack:
      store_trial(&record);
      break;
    case TrialStep::kUndone:
      set_version(record.version);
      set_error("the last update did not work and was undone");
      ESP_LOGW(kTag, "the update to %s did not work and was undone", record.version);
      return;
    case TrialStep::kForget:
      store_trial(nullptr);
      return;
  }
  ESP_LOGE(kTag, "going back to the previous image");
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  if (other != nullptr && other != running && esp_ota_set_boot_partition(other) == ESP_OK) esp_restart();
  // Better this image than none
  ESP_LOGE(kTag, "there is no previous image to go back to");
  store_trial(nullptr);
}

bool image_is_new() { return g_on_trial; }

void confirm_when_working(const NetworkServer& server) {
  TrialWatch watch;
  while (g_on_trial) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    lanot_net_status_t status = {};  // of a network that never started: nothing works
    const bool known = lanot_net_get_status(&status) == LANOT_OK;
    const char* reason = nullptr;
    switch (watch.update(status, known && server.started(), uptime(), reason)) {
      case TrialWatch::Verdict::kWait:
        break;
      case TrialWatch::Verdict::kRestart:
        ESP_LOGE(kTag, "the new image does not get anywhere, restarting");
        esp_restart();
        break;
      case TrialWatch::Verdict::kKeep:
        if (store_trial(nullptr) == ESP_OK) {
          ESP_LOGI(kTag, "new image confirmed: %s", reason);
          g_on_trial = false;
        } else {
          ESP_LOGE(kTag, "cannot store that the new image works, trying again in a minute");
          watch = TrialWatch();
        }
        break;
    }
  }
}

}  // namespace prometheus::ota

using namespace prometheus::ota;

extern "C" lanot_err_t lanot_ota_set_source(const char* url) {
  const lanot_err_t error = g_source.set_built_in(url);
  if (error == LANOT_ERR_INVALID_ARG) {
    ESP_LOGE(kTag, "the source has to be a plain http:// address, there is no TLS on this chip");
  }
  return error;
}

extern "C" const char* lanot_ota_change_source(const char* url) {
  // The task of the update reads it. Only commands start one, and they have the platform lock, as this has
  if (g_busy) return "An update is running already";
  const char* problem = g_source.change(url);
  if (problem == nullptr) log_source();
  return problem;
}

extern "C" const char* lanot_ota_describe_source(void) { return g_source.describe(); }

extern "C" lanot_ota_start_t lanot_ota_start(void) {
  if (!kEnabled) return LANOT_OTA_NO_KEY;
  if (g_source.url()[0] == '\0') return LANOT_OTA_NO_SOURCE;
  portENTER_CRITICAL();  // this CPU has no atomic exchange
  const bool busy = g_busy;
  g_busy = true;
  portEXIT_CRITICAL();
  if (busy) return LANOT_OTA_BUSY;
  lanot_ota_start_t result = LANOT_OTA_STARTED;
  if (g_on_trial) {
    result = LANOT_OTA_ON_TRIAL;
  } else if (g_tried && xTaskGetTickCount() - g_last_end < pdMS_TO_TICKS(LANOT_OTA_PAUSE_S * 1000)) {
    result = LANOT_OTA_TOO_SOON;
  } else {
    set_error("");
    set_state(LANOT_OTA_CONNECTING, 0);
    if (xTaskCreate(update_task, "ota", LANOT_OTA_STACK, nullptr, kPriority, nullptr) != pdPASS) {
      set_state(LANOT_OTA_IDLE, 0);
      result = LANOT_OTA_FAILED;
    }
  }
  if (result != LANOT_OTA_STARTED) g_busy = false;
  return result;
}

extern "C" bool lanot_ota_on_trial(void) { return g_on_trial; }

extern "C" void lanot_ota_get_status(lanot_ota_status_t* status) {
  portENTER_CRITICAL();
  *status = g_status;
  portEXIT_CRITICAL();
}
