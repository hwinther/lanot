// Fetches an image over HTTPS into the inactive slot, on ESP-IDF.
//
// The slot in use does not change until everything has been checked, so an update that stops anywhere, power cuts
// included, leaves the device on the image it was running.
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lanot/lanot_ota.h"
#include "mbedtls/x509.h"
#include "prometheus_ota/board.hpp"
#include "prometheus_ota/confirm.hpp"
#include "prometheus_ota/image_trailer.hpp"
#include "prometheus_ota/update_rules.hpp"
#include "prometheus_ota/update_source.hpp"
#include "psa/crypto.h"
#include "sdkconfig.h"

namespace prometheus::ota {

namespace {

constexpr char kTag[] = "ota";

// At the priority of the idle task, which then gets its share: a TLS handshake can compute for seconds, and the task
// watchdog resets the chip when the idle task does not run.
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY;
constexpr int kNetworkTimeoutMs = 15000;
constexpr int64_t kDeadlineUs = 15LL * 60 * 1000000;
constexpr uint32_t kRestartDelayMs = 2000;  // to let clients see that it worked

// From src/firmware/keys or LANOT_OTA_PUBLIC_KEY, see CMakeLists.txt
constexpr PublicKeys kKeys = PublicKeys::parse(LANOT_OTA_PUBLIC_KEYS);
static_assert(kKeys.valid(), "LANOT_OTA_PUBLIC_KEYS is not what tools/ota_image.py public-key prints");

// Where the linker script puts the section of LANOT_BOARD_RECORD
constexpr size_t kBoardOffset =
    sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);
static_assert(kBoardOffset == 288, "it is in every image");

constexpr SourceRules kSourceRules = {Scheme::kHttps, CONFIG_IDF_TARGET, kBoardRecord.name};
UpdateSource g_source(kSourceRules);
std::atomic<bool> g_busy{false};
std::atomic<int64_t> g_last_end_us{0};  // 0: no attempt since startup
portMUX_TYPE g_status_lock = portMUX_INITIALIZER_UNLOCKED;
lanot_ota_status_t g_status;

void set_state(lanot_ota_state_t state, int percent) {
  taskENTER_CRITICAL(&g_status_lock);
  g_status.state = state;
  g_status.percent = percent;
  taskEXIT_CRITICAL(&g_status_lock);
}

void set_error(const char* text) {
  char error[LANOT_OTA_ERROR_SIZE];
  strlcpy(error, text, sizeof error);
  taskENTER_CRITICAL(&g_status_lock);
  memcpy(g_status.error, error, sizeof error);
  taskEXIT_CRITICAL(&g_status_lock);
}

void set_version(const char* version) {
  char text[LANOT_OTA_VERSION_SIZE];
  copy_version(text, version);
  taskENTER_CRITICAL(&g_status_lock);
  memcpy(g_status.version, text, sizeof text);
  taskEXIT_CRITICAL(&g_status_lock);
}

class PartitionReader : public ImageReader {
 public:
  explicit PartitionReader(const esp_partition_t* partition) : partition_(partition) {}
  bool read(size_t offset, void* buffer, size_t length) override {
    // Every read stops the other core and the code in flash for a moment, and there are thousands in a row
    if (offset / kPauseEvery != pause_) {
      pause_ = offset / kPauseEvery;
      vTaskDelay(1);
    }
    return esp_partition_read(partition_, offset, buffer, length) == ESP_OK;
  }

 private:
  static constexpr size_t kPauseEvery = 32 * 1024;
  const esp_partition_t* partition_;
  size_t pause_ = 0;
};

class PsaCrypto : public Crypto {
 public:
  ~PsaCrypto() { psa_hash_abort(&hash_); }

  bool sha256_begin() override {
    psa_hash_abort(&hash_);
    return psa_hash_setup(&hash_, PSA_ALG_SHA_256) == PSA_SUCCESS;
  }
  bool sha256_update(const void* data, size_t length) override {
    return psa_hash_update(&hash_, static_cast<const uint8_t*>(data), length) == PSA_SUCCESS;
  }
  bool sha256_end(uint8_t (&digest)[kDigestSize]) override {
    size_t length = 0;
    return psa_hash_finish(&hash_, digest, sizeof digest, &length) == PSA_SUCCESS && length == sizeof digest;
  }
  bool verify_p256(const uint8_t (&key)[kP256KeySize], const uint8_t (&digest)[kDigestSize],
                   const uint8_t (&signature)[kP256SignatureSize]) override {
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t id = PSA_KEY_ID_NULL;
    if (psa_import_key(&attributes, key, sizeof key, &id) != PSA_SUCCESS) return false;
    const psa_status_t status =
        psa_verify_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest, sizeof digest, signature, sizeof signature);
    psa_destroy_key(id);
    return status == PSA_SUCCESS;
  }

 private:
  psa_hash_operation_t hash_ = PSA_HASH_OPERATION_INIT;
};

ImageInfo info_of(const esp_app_desc_t& description) {
  return {description.project_name, description.version, description.app_elf_sha256};
}

// What esp_https_ota does not tell when it cannot begin.
struct Connection {
  int http_status = 0;
  int tls_error = 0;
};

esp_err_t on_http_event(esp_http_client_event_t* event) {
  Connection& connection = *static_cast<Connection*>(event->user_data);
  if (event->event_id == HTTP_EVENT_ON_STATUS_CODE) {
    connection.http_status = esp_http_client_get_status_code(event->client);
  } else if (event->event_id == HTTP_EVENT_DISCONNECTED || event->event_id == HTTP_EVENT_ERROR) {
    int code = 0;
    if (event->data != nullptr) {
      esp_tls_get_and_clear_last_error(static_cast<esp_tls_error_handle_t>(event->data), &code, nullptr);
    }
    if (code != 0) connection.tls_error = abs(code);
  }
  return ESP_OK;
}

void describe_failed_begin(esp_err_t error, const Connection& connection, char (&text)[LANOT_OTA_ERROR_SIZE]) {
  // 3xx is not an error by itself: what matters then is the server it pointed to
  if (connection.http_status >= 400) {
    snprintf(text, sizeof text, "the server answered with status %d", connection.http_status);
  } else if (connection.tls_error == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
             connection.tls_error == -MBEDTLS_ERR_X509_FATAL_ERROR) {
    // The first is a wrong name, the second what the bundle answers when it does not know the authority
    strlcpy(text, "the certificate of the server is not trusted", sizeof text);
  } else if (connection.tls_error != 0) {
    snprintf(text, sizeof text, "no secure connection (-0x%x)", static_cast<unsigned>(connection.tls_error));
  } else {
    snprintf(text, sizeof text, "cannot connect: %s", esp_err_to_name(error));
  }
}

// Everything between an open connection and an image that may be started. Returns nullptr if all is well.
const char* download(esp_https_ota_handle_t handle, const esp_partition_t* slot, char (&text)[LANOT_OTA_ERROR_SIZE]) {
  const int64_t deadline = esp_timer_get_time() + kDeadlineUs;
  const int size = esp_https_ota_get_image_size(handle);
  if (size <= 0) return "the server does not tell the size of the image";
  if (static_cast<uint32_t>(size) > slot->size) return "the image does not fit";

  esp_app_desc_t offered;
  if (esp_https_ota_get_img_desc(handle, &offered) != ESP_OK) return "this is not a firmware image";
  set_version(offered.version);
  const esp_app_desc_t& running = *esp_app_get_description();
  const char* reason = reject_image(info_of(running), info_of(offered));
  if (reason != nullptr) return reason;

  set_state(LANOT_OTA_DOWNLOADING, 0);
  int percent = 0;
  esp_err_t error;
  // The first call also checks the chip, before anything is erased
  while ((error = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
    if (esp_timer_get_time() > deadline) return "the download took too long";
    const int now = static_cast<int>(static_cast<int64_t>(esp_https_ota_get_image_len_read(handle)) * 100 / size);
    if (now != percent) set_state(LANOT_OTA_DOWNLOADING, percent = now);
  }
  if (error != ESP_OK) {
    snprintf(text, sizeof text, "download failed: %s", esp_err_to_name(error));
    return text;
  }
  if (!esp_https_ota_is_complete_data_received(handle)) return "the download was cut off";

  set_state(LANOT_OTA_VERIFYING, 100);
  // Read back from flash, so that this also covers what was written.
  PartitionReader reader(slot);
  PsaCrypto crypto;
  if (psa_crypto_init() != PSA_SUCCESS) return describe(ImageError::kCrypto);
  const ImageError image_error = verify_image(reader, static_cast<size_t>(size), PayloadType::kApp, kKeys, crypto);
  if (image_error != ImageError::kNone) return describe(image_error);
  // Only now, because esp_https_ota does not hand out this part of the image before it is in flash. It is not the slot to
  // start from yet
  BoardRecord board;
  if (!reader.read(kBoardOffset, &board, sizeof board)) return describe(ImageError::kRead);
  return reject_board(kBoardRecord, board, text);
}

// Returns nullptr when the new image is the one to start next.
const char* update(char (&text)[LANOT_OTA_ERROR_SIZE]) {
  const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
  if (slot == nullptr) return "no slot to install into";

  Connection connection;
  esp_http_client_config_t http = {};
  http.url = g_source.url();
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.timeout_ms = kNetworkTimeoutMs;
  http.buffer_size = LANOT_OTA_RECEIVE_BUFFER;
  http.buffer_size_tx = LANOT_OTA_SEND_BUFFER;
  http.event_handler = on_http_event;
  http.user_data = &connection;
  // Notices a connection that is gone while the server has nothing to send, which a timeout does not
  http.keep_alive_enable = true;
  esp_https_ota_config_t config = {};
  config.http_config = &http;
  config.partition.staging = slot;

  esp_https_ota_handle_t handle = nullptr;
  esp_err_t error = esp_https_ota_begin(&config, &handle);
  if (error != ESP_OK) {
    describe_failed_begin(error, connection, text);
    return text;
  }
  const char* reason = download(handle, slot, text);
  if (reason != nullptr) {
    esp_https_ota_abort(handle);
    return reason;
  }
  // Checks the image once more, the way the bootloader does, and makes it the one to start
  error = esp_https_ota_finish(handle);
  if (error == ESP_OK) return nullptr;
  snprintf(text, sizeof text, "cannot install the image: %s", esp_err_to_name(error));
  return text;
}

void update_task(void*) {
  char text[LANOT_OTA_ERROR_SIZE];
  const char* error = update(text);
  ESP_LOGI(kTag, "stack left %u, lowest free heap %" PRIu32, static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
           esp_get_minimum_free_heap_size());
  if (error == nullptr) {
    ESP_LOGW(kTag, "update installed, restarting");
    set_state(LANOT_OTA_RESTARTING, 100);
    vTaskDelay(pdMS_TO_TICKS(kRestartDelayMs));
    esp_restart();
  }
  ESP_LOGE(kTag, "no update: %s", error);
  set_error(error);
  set_state(LANOT_OTA_IDLE, 0);
  g_last_end_us = esp_timer_get_time();
  g_busy = false;
  vTaskDelete(nullptr);
}

// The status is lost in the restart, so this is where the user learns that an update did not work out.
void report_rollback() {
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (other == nullptr || esp_ota_get_state_partition(other, &state) != ESP_OK ||
      (state != ESP_OTA_IMG_ABORTED && state != ESP_OTA_IMG_INVALID)) {
    return;
  }
  esp_app_desc_t description;
  if (esp_ota_get_partition_description(other, &description) != ESP_OK) return;
  set_version(description.version);
  set_error("the last update did not work and was undone");
  ESP_LOGW(kTag, "the last update did not work and was undone");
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
  report_rollback();
}

}  // namespace prometheus::ota

using namespace prometheus::ota;

extern "C" lanot_err_t lanot_ota_set_source(const char* url) {
  return g_source.set_built_in(url);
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
  if (g_source.url()[0] == '\0') return LANOT_OTA_NO_SOURCE;
  if (g_busy.exchange(true)) return LANOT_OTA_BUSY;
  lanot_ota_start_t result = LANOT_OTA_STARTED;
  const int64_t last_end = g_last_end_us;
  if (image_is_new()) {
    result = LANOT_OTA_ON_TRIAL;
  } else if (last_end != 0 && esp_timer_get_time() - last_end < LANOT_OTA_PAUSE_S * 1000000LL) {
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

extern "C" bool lanot_ota_on_trial(void) { return image_is_new(); }

extern "C" bool lanot_ota_checks_signatures(void) { return kKeys.size() > 0; }

extern "C" void lanot_ota_get_status(lanot_ota_status_t* status) {
  taskENTER_CRITICAL(&g_status_lock);
  *status = g_status;
  taskEXIT_CRITICAL(&g_status_lock);
}
