#include "prometheus/bridge_task.hpp"

#include <atomic>
#include <cstring>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "prometheus/bridge.hpp"

namespace prometheus {

namespace {

const char* const kTag = "bridge";
const char* const kNamespace = "lanot_bridge";
const char* const kKeys = "keys";      // blob, a NodeKeys
const char* const kWanted = "wanted";  // blob, a WantedVersions

constexpr uint32_t kStack = 4096;
// Above the servers and the network task, below lwIP and WiFi: a node listens for 50 ms only
constexpr UBaseType_t kPriority = 10;
constexpr UBaseType_t kQueueLength = 12;  // the messages of one heartbeat
constexpr uint32_t kIdleMs = 10000;       // how old the channel in `status` can be

static_assert(kNodeAddressSize == ESP_NOW_ETH_ALEN, "a MAC address");
static_assert(kMaxNodeMessage == ESP_NOW_MAX_DATA_LEN, "what every version of ESP-NOW can carry");
static_assert(kMaxBridgeNodes <= ESP_NOW_MAX_TOTAL_PEER_NUM, "answers go to that many nodes");

struct Event {
  enum class Type : uint8_t { kReceived, kDelivered, kRadio };
  Type type;
  uint8_t address[kNodeAddressSize];
  uint8_t length;
  char data[kMaxNodeMessage];
};

QueueHandle_t g_queue = nullptr;
StaticSemaphore_t g_mutex_memory;
SemaphoreHandle_t g_mutex = nullptr;
std::atomic<bool> g_radio_started{false};
std::atomic<uint32_t> g_lost{0};
bool (*g_settled)() = nullptr;

// Both in the WiFi task, which must not wait.
void on_received(const esp_now_recv_info_t* info, const uint8_t* data, int length) {
  // Longer ones and those to everyone are from other devices
  if (length <= 0 || length > static_cast<int>(kMaxNodeMessage) || (info->des_addr[0] & 1) != 0) return;
  Event event;
  event.type = Event::Type::kReceived;
  memcpy(event.address, info->src_addr, sizeof event.address);
  event.length = static_cast<uint8_t>(length);
  memcpy(event.data, data, event.length);
  if (xQueueSend(g_queue, &event, 0) != pdTRUE) ++g_lost;
}

void on_sent(const esp_now_send_info_t* info, esp_now_send_status_t status) {
  if (status != ESP_NOW_SEND_SUCCESS) return;
  Event event;
  event.type = Event::Type::kDelivered;
  memcpy(event.address, info->des_addr, sizeof event.address);
  xQueueSend(g_queue, &event, 0);
}

class IdfBridgeHal final : public BridgeHal {
 public:
  int64_t now_us() override { return esp_timer_get_time(); }

  bool send(const uint8_t (&node)[kNodeAddressSize], const char* data, size_t length) override {
    if (!esp_now_is_peer_exist(node)) {
      esp_now_peer_info_t peer = {};
      memcpy(peer.peer_addr, node, sizeof peer.peer_addr);
      peer.channel = 0;  // the one of the access point, whichever that is
      peer.ifidx = WIFI_IF_STA;
      esp_err_t error = esp_now_add_peer(&peer);
      if (error == ESP_ERR_ESPNOW_FULL) {  // nodes whose keys were removed since
        esp_now_peer_info_t oldest = {};
        if (esp_now_fetch_peer(true, &oldest) == ESP_OK) esp_now_del_peer(oldest.peer_addr);
        error = esp_now_add_peer(&peer);
      }
      if (error != ESP_OK) return false;
    }
    return esp_now_send(node, reinterpret_cast<const uint8_t*>(data), length) == ESP_OK;
  }

  bool settled() override {
    if (!settled_) settled_ = g_settled();  // it reads the flash, and does not change back
    return settled_;
  }

  void lock() override { xSemaphoreTake(g_mutex, portMAX_DELAY); }
  void unlock() override { xSemaphoreGive(g_mutex); }

 private:
  bool settled_ = false;
};

class NvsBridgeStore final : public BridgeStore {
 public:
  bool load(NodeKeys* keys, WantedVersions* wanted) override {
    *keys = {};
    *wanted = {};
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READONLY, &nvs);
    if (error == ESP_ERR_NVS_NOT_FOUND) return true;  // nothing has been stored yet
    if (error == ESP_OK) {
      error = read(nvs, kKeys, keys, sizeof *keys);
      if (error == ESP_OK) error = read(nvs, kWanted, wanted, sizeof *wanted);
      nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot read NVS: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }
  bool save_keys(const NodeKeys& keys) override { return save(kKeys, &keys, sizeof keys); }
  bool save_wanted(const WantedVersions& wanted) override { return save(kWanted, &wanted, sizeof wanted); }

 private:
  static esp_err_t read(nvs_handle_t nvs, const char* name, void* out, size_t size) {
    size_t stored = size;
    const esp_err_t error = nvs_get_blob(nvs, name, out, &stored);
    if (error == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    return error == ESP_OK && stored != size ? ESP_ERR_NVS_INVALID_LENGTH : error;
  }
  static bool save(const char* name, const void* data, size_t size) {
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
      error = nvs_set_blob(nvs, name, data, size);
      if (error == ESP_OK) error = nvs_commit(nvs);
      nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot write to NVS: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }
};

IdfBridgeHal g_hal;
NvsBridgeStore g_store;

esp_err_t start_radio() {
  esp_now_deinit();  // an error when it has not been started. Forgets the peers; send() adds them again
  ESP_RETURN_ON_ERROR(esp_now_init(), kTag, "esp_now_init");
  ESP_RETURN_ON_ERROR(esp_now_register_recv_cb(on_received), kTag, "esp_now_register_recv_cb");
  ESP_RETURN_ON_ERROR(esp_now_register_send_cb(on_sent), kTag, "esp_now_register_send_cb");
  // By default the radio of a station sleeps between the beacons of its access point
  return esp_wifi_set_ps(WIFI_PS_NONE);
}

void bridge_task(void* argument) {
  Bridge& bridge = *static_cast<Bridge*>(argument);
  static Event event;
  bool running = false;
  while (true) {
    const bool received = xQueueReceive(g_queue, &event, pdMS_TO_TICKS(kIdleMs)) == pdTRUE;
    if (g_radio_started.exchange(false)) {
      const esp_err_t error = start_radio();
      running = error == ESP_OK;
      if (!running) ESP_LOGE(kTag, "ESP-NOW does not start: %s", esp_err_to_name(error));
    }
    if (received && event.type == Event::Type::kReceived) bridge.receive(event.address, event.data, event.length);
    if (received && event.type == Event::Type::kDelivered) bridge.delivered(event.address);
    if (!received || event.type == Event::Type::kRadio) {
      uint8_t channel = 0;
      wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
      if (running) esp_wifi_get_channel(&channel, &second);
      set_bridge_radio(channel, g_lost);
    }
  }
}

}  // namespace

lanot_err_t register_idf_bridge(bool (*settled)()) {
  g_settled = settled;
  // Here and not with the task: the console can run commands before that
  if (g_mutex == nullptr) g_mutex = xSemaphoreCreateMutexStatic(&g_mutex_memory);
  return register_bridge(g_hal, g_store);
}

lanot_err_t start_bridge_task() {
  Bridge* const bridge = configured_bridge();
  if (bridge == nullptr) return LANOT_OK;
  g_queue = xQueueCreate(kQueueLength, sizeof(Event));
  if (g_queue == nullptr) return LANOT_ERR_NO_MEM;
  bridge->begin();
  uint8_t mac[kNodeAddressSize] = {};
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_read_mac(mac, ESP_MAC_WIFI_STA));
  ESP_LOGI(kTag, "the address for the nodes is " MACSTR, MAC2STR(mac));
  return xTaskCreate(bridge_task, "bridge", kStack, bridge, kPriority, nullptr) == pdPASS ? LANOT_OK : LANOT_ERR_NO_MEM;
}

void bridge_radio_started() {
  if (g_queue == nullptr) return;
  g_radio_started = true;
  static const Event event = {Event::Type::kRadio, {}, 0, {}};
  xQueueSend(g_queue, &event, 0);  // when it is full, the task runs anyway
}

}  // namespace prometheus
