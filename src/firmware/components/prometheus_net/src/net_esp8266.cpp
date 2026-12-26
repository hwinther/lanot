// lanot_net.h on ESP8266_RTOS_SDK: the radio, NVS, and the task that runs the state machine. The counterpart of
// net_idf.cpp, with the older network interface and the smaller WiFi API of this SDK. Keep the two alike.
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "tcpip_adapter.h"

#include "lanot/lanot_net.h"
#include "net_link.hpp"
#include "net_machine.hpp"
#include "net_scan.hpp"
#include "net_text.hpp"

namespace prometheus::net {
namespace {

constexpr char kTag[] = "net";
constexpr char kNamespace[] = "lanot_net";
constexpr char kStationKey[] = "station";     // blob, a Credentials
constexpr char kSetupKey[] = "setup_psk";     // string
constexpr uint32_t kTaskStack = 4096;
constexpr UBaseType_t kTaskPriority = 5;
constexpr UBaseType_t kQueueLength = 16;
constexpr uint8_t kSetupMaxClients = 4;
constexpr uint8_t kLastChannel = 13;
constexpr uint32_t kScanPause = 100;  // ms, about one beacon

// The clock consists of two values that the tick interrupt changes.
int64_t now_ms() {
  portENTER_CRITICAL();
  const int64_t now = esp_timer_get_time();
  portEXIT_CRITICAL();
  return now / 1000;
}

// Returns from the function with the error, if there is one.
#define RETURN_ON_ERROR(expression, what)                     \
  do {                                                        \
    const esp_err_t error_ = (expression);                    \
    if (error_ != ESP_OK) {                                   \
      ESP_LOGE(kTag, "%s: %s", what, esp_err_to_name(error_)); \
      return error_;                                          \
    }                                                         \
  } while (false)

struct Message {
  enum class Type : uint8_t {
    kAssociated,  // reason is the wifi_auth_mode_t
    kGotAddress,
    kLostAddress,
    kDisconnected,
    kClientJoined,
    kClientLeft,
    kSetCredentials,  // from pending_
    kForget,
    kOpenSetup,
    kScan,
    kScanDone,
  };
  Type type;
  uint8_t reason;
  ip4_addr_t address;
};

lanot_net_error_t error_of(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
      return LANOT_NET_ERROR_NOT_FOUND;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_802_1X_AUTH_FAILED:
      return LANOT_NET_ERROR_AUTH;
    default:
      return LANOT_NET_ERROR_OTHER;
  }
}

// The numbers that reason_name() has names for.
static_assert(WIFI_REASON_UNSPECIFIED == 1 && WIFI_REASON_AUTH_EXPIRE == 2 && WIFI_REASON_AUTH_LEAVE == 3 &&
                  WIFI_REASON_ASSOC_EXPIRE == 4 && WIFI_REASON_ASSOC_TOOMANY == 5 &&
                  WIFI_REASON_NOT_AUTHED == 6 && WIFI_REASON_NOT_ASSOCED == 7 &&
                  WIFI_REASON_ASSOC_LEAVE == 8 && WIFI_REASON_MIC_FAILURE == 14 &&
                  WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT == 15 && WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT == 16 &&
                  WIFI_REASON_802_1X_AUTH_FAILED == 23,
              "the SDK has other numbers than IEEE 802.11");
static_assert(WIFI_REASON_BEACON_TIMEOUT == 200 && WIFI_REASON_NO_AP_FOUND == 201 && WIFI_REASON_AUTH_FAIL == 202 &&
                  WIFI_REASON_ASSOC_FAIL == 203 && WIFI_REASON_HANDSHAKE_TIMEOUT == 204 &&
                  WIFI_REASON_CONNECTION_FAIL == 205 && WIFI_REASON_AP_TSF_RESET == 206 &&
                  WIFI_REASON_BASIC_RATE_NOT_SUPPORT == 207,
              "the SDK has changed its numbers");

class MutexGuard {
 public:
  explicit MutexGuard(SemaphoreHandle_t mutex) : mutex_(mutex) { xSemaphoreTake(mutex_, portMAX_DELAY); }
  ~MutexGuard() { xSemaphoreGive(mutex_); }
  MutexGuard(const MutexGuard&) = delete;
  MutexGuard& operator=(const MutexGuard&) = delete;

 private:
  SemaphoreHandle_t mutex_;
};

class Network final : public Radio {
 public:
  explicit Network(const lanot_net_config_t& config)
      : callback_(config.callback), callback_ctx_(config.callback_ctx), machine_(*this, window_ms(config), config.station_only),
        power_save_(config.power_save),
        sample_signal_(!config.station_only) {
    snprintf(device_name_, sizeof device_name_, "%s", config.device_name);
    make_hostname(config.own_name, device_name_, status_.hostname);
    uint8_t mac[6] = {};
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
    make_setup_ssid(config.device_name, mac, status_.setup_ssid);
  }

  // Everything but the task, so that the callback finds the interface working.
  esp_err_t init();
  esp_err_t start();

  // Any task.
  void status(lanot_net_status_t* out);
  void link(lanot_net_link_t* out);
  bool setup_password(char* buffer, size_t size);
  esp_err_t set_credentials(const Credentials& credentials);
  void set_own_name(const char* own_name);
  lanot_err_t scan();
  lanot_err_t network(size_t index, char (&name)[LANOT_NET_SSID_SIZE]);
  esp_err_t request(Message::Type type);

  // Radio, network task only.
  void set_radio(bool station, bool setup) override;
  bool connect(const Credentials& credentials) override;
  void disconnect() override;
  bool start_scan() override;
  void stop_scan() override;
  void store(const Credentials* credentials) override;
  void notify(lanot_net_event_t event) override;

 private:
  static int64_t window_ms(const lanot_net_config_t& config) {
    if (config.setup_window_s == LANOT_NET_SETUP_WINDOW_FOREVER) return Machine::kNever;
    const uint32_t seconds = config.setup_window_s != 0 ? config.setup_window_s : LANOT_NET_SETUP_WINDOW_DEFAULT_S;
    return static_cast<int64_t>(seconds) * 1000;
  }
  static void on_event(void* self, esp_event_base_t base, int32_t id, void* data);
  static void run(void* self) { static_cast<Network*>(self)->loop(); }

  esp_err_t load();
  [[noreturn]] void loop();
  void handle(const Message& message);
  void sample_signal();
  void publish();
  void update_scan() { scan_.update(machine_.scanning(), machine_.can_scan(), machine_.setup_open()); }
  bool scan_channel();
  void collect_scan();
  esp_err_t start_radio();
  esp_err_t apply_hostname();
  void apply_power_save();
  esp_err_t prepare_setup_password();
  esp_err_t configure_setup();

  const lanot_net_callback_t callback_;
  void* const callback_ctx_;
  char device_name_[LANOT_NET_HOSTNAME_SIZE];
  Machine machine_;
  const lanot_net_power_save_t power_save_;
  const bool sample_signal_;
  QueueHandle_t queue_ = nullptr;

  // Network task only.
  wifi_mode_t radio_mode_ = WIFI_MODE_NULL;
  bool radio_started_ = false;
  bool power_save_logged_ = false;
  int64_t signal_at_ = 0;  // when to look at the signal next
  ip4_addr_t address_ = {};
  bool needs_encryption_ = false;  // the network that connect() was called for has a password
  bool refused_ = false;           // it turned out to have none, or outdated encryption
  uint8_t scan_channel_ = 0;
  Credentials stored_ = {};
  bool has_stored_ = false;

  SemaphoreHandle_t mutex_ = nullptr;
  // Guarded by mutex_.
  lanot_net_status_t status_ = {};
  LinkHistory link_;
  Credentials pending_ = {};
  Scan scan_;
  char setup_password_[kSetupPasswordLength + 1] = {};
};

// --- Startup ---

esp_err_t Network::init() {
  mutex_ = xSemaphoreCreateMutex();
  queue_ = xQueueCreate(kQueueLength, sizeof(Message));
  if (mutex_ == nullptr || queue_ == nullptr) return ESP_ERR_NO_MEM;
  RETURN_ON_ERROR(load(), "cannot read NVS");

  tcpip_adapter_init();
  const esp_err_t loop = esp_event_loop_create_default();
  if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) return loop;  // the application may have made it

  // The driver gets the credentials from here every time and must not keep a copy in flash.
  wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
  wifi.nvs_enable = 0;
  RETURN_ON_ERROR(esp_wifi_init(&wifi), "esp_wifi_init");
  RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), "esp_wifi_set_storage");

  RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, this), "events");
  RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, this), "events");
  RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_event, this), "events");
  return ESP_OK;
}

esp_err_t Network::start() {
  return xTaskCreate(run, "net", kTaskStack, this, kTaskPriority, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t Network::load() {
  nvs_handle_t nvs = 0;
  esp_err_t err = nvs_open(kNamespace, NVS_READONLY, &nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;  // nothing has been stored yet
  if (err != ESP_OK) return err;

  size_t size = sizeof stored_;
  err = nvs_get_blob(nvs, kStationKey, &stored_, &size);
  Credentials checked;
  stored_.ssid[sizeof stored_.ssid - 1] = '\0';
  stored_.password[sizeof stored_.password - 1] = '\0';
  has_stored_ =
      err == ESP_OK && size == sizeof stored_ && make_credentials(stored_.ssid, stored_.password, &checked);
  if (!has_stored_) {
    stored_ = {};
    if (err != ESP_ERR_NVS_NOT_FOUND) {
      status_.credentials_unusable = true;
      ESP_LOGE(kTag, "the stored credentials are unusable (%s)", esp_err_to_name(err));
    }
  }

  size = sizeof setup_password_;
  err = nvs_get_str(nvs, kSetupKey, setup_password_, &size);
  if (err != ESP_OK || strlen(setup_password_) != kSetupPasswordLength) setup_password_[0] = '\0';
  nvs_close(nvs);
  return ESP_OK;
}

// --- The task ---

void Network::loop() {
  machine_.start(has_stored_ ? &stored_ : nullptr, now_ms());
  stored_ = {};
  while (true) {
    sample_signal();
    publish();
    int64_t next = machine_.next();
    if (sample_signal_ && machine_.link().connected && signal_at_ < next) next = signal_at_;
    TickType_t ticks = portMAX_DELAY;
    if (next != Machine::kNever) {
      int64_t delay = next - now_ms();
      if (delay < 0) delay = 0;
      if (delay > 60000) delay = 60000;  // pdMS_TO_TICKS overflows on long delays
      ticks = pdMS_TO_TICKS(static_cast<uint32_t>(delay)) + 1;
    }
    Message message;
    if (xQueueReceive(queue_, &message, ticks) == pdTRUE) handle(message);
    machine_.tick(now_ms());
  }
}

// Nothing goes on the air for this: the driver has it from the last beacon.
void Network::sample_signal() {
  const int64_t now = now_ms();
  if (!sample_signal_ || !machine_.link().connected || now < signal_at_) return;
  signal_at_ = now + kSignalInterval;
  wifi_ap_record_t ap;
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) machine_.on_signal(ap.rssi);
}

void Network::handle(const Message& message) {
  const int64_t now = now_ms();
  switch (message.type) {
    case Message::Type::kAssociated:
      // The driver only has a threshold for scans that take the first network they find. Leaving before there is an
      // address ends in kDisconnected.
      refused_ = needs_encryption_ && message.reason < WIFI_AUTH_WPA2_PSK;
      if (refused_) {
        ESP_LOGW(kTag, "leaving, the network does not have WPA2 or newer");
        disconnect();
      }
      break;
    case Message::Type::kGotAddress:
      if (refused_) break;
      address_ = message.address;
      ESP_LOGI(kTag, "connected, ip " IPSTR, IP2STR(&address_));
      machine_.on_connected(now);
      break;
    case Message::Type::kLostAddress:
      machine_.on_address_lost(now);
      break;
    case Message::Type::kDisconnected:
      ESP_LOGW(kTag, "not connected, reason %u", message.reason);
      machine_.on_disconnected(refused_ ? LANOT_NET_ERROR_NOT_FOUND : error_of(message.reason), now,
                               message.reason);
      refused_ = false;
      break;
    case Message::Type::kClientJoined:
      machine_.on_setup_client(true, now);
      break;
    case Message::Type::kClientLeft:
      machine_.on_setup_client(false, now);
      break;
    case Message::Type::kSetCredentials: {
      Credentials credentials;
      {
        MutexGuard guard(mutex_);
        credentials = pending_;
        pending_ = {};
      }
      // Empty when two requests came in at once and the first message took the last one.
      if (credentials.ssid[0] != '\0') machine_.set_credentials(credentials, now);
      break;
    }
    case Message::Type::kForget:
      ESP_LOGW(kTag, "forgetting the WiFi credentials");
      machine_.forget(now);
      break;
    case Message::Type::kOpenSetup:
      machine_.open_setup(now);
      break;
    case Message::Type::kScan: {
      machine_.scan(now);
      MutexGuard guard(mutex_);
      scan_.taken();
      update_scan();
      break;
    }
    case Message::Type::kScanDone:
      if (!machine_.scanning()) break;  // stopped, and collected then
      collect_scan();
      if (++scan_channel_ <= kLastChannel) {
        vTaskDelay(pdMS_TO_TICKS(kScanPause));
        if (scan_channel()) break;
      }
      machine_.on_scan_done();
      break;
  }
}

void Network::on_event(void* self, esp_event_base_t base, int32_t id, void* data) {
  Message message = {};
  if (base == IP_EVENT) {
    if (id == IP_EVENT_STA_GOT_IP) {
      message.type = Message::Type::kGotAddress;
      message.address = static_cast<const ip_event_got_ip_t*>(data)->ip_info.ip;
    } else {
      message.type = Message::Type::kLostAddress;
    }
  } else {
    switch (id) {
      case WIFI_EVENT_STA_START: {
        // The interface exists from here on: the SDK's own handler came first
        const esp_err_t err = static_cast<Network*>(self)->apply_hostname();
        if (err != ESP_OK) ESP_LOGW(kTag, "hostname: %s", esp_err_to_name(err));
        return;
      }
      case WIFI_EVENT_STA_CONNECTED:
        message.type = Message::Type::kAssociated;
        message.reason = static_cast<uint8_t>(static_cast<const wifi_event_sta_connected_t*>(data)->authmode);
        break;
      case WIFI_EVENT_STA_DISCONNECTED:
        message.type = Message::Type::kDisconnected;
        message.reason = static_cast<const wifi_event_sta_disconnected_t*>(data)->reason;
        break;
      case WIFI_EVENT_SCAN_DONE:
        message.type = Message::Type::kScanDone;
        break;
      case WIFI_EVENT_AP_STACONNECTED:
        message.type = Message::Type::kClientJoined;
        break;
      case WIFI_EVENT_AP_STADISCONNECTED:
        message.type = Message::Type::kClientLeft;
        break;
      default:
        return;
    }
  }
  // This is the event task of the whole system, so it cannot wait for long.
  if (xQueueSend(static_cast<Network*>(self)->queue_, &message, pdMS_TO_TICKS(100)) != pdTRUE) {
    ESP_LOGE(kTag, "lost an event, the network task is busy");
  }
}

// --- Any task ---

void Network::publish() {
  const Credentials* active = machine_.active();
  tcpip_adapter_ip_info_t setup_address = {};
  tcpip_adapter_get_ip_info(TCPIP_ADAPTER_IF_AP, &setup_address);
  const lanot_net_mode_t mode = machine_.mode();
  const ip4_addr_t address = mode == LANOT_NET_CONNECTED ? address_ : setup_address.ip;
  const bool has_address = mode == LANOT_NET_CONNECTED || radio_mode_ == WIFI_MODE_AP || radio_mode_ == WIFI_MODE_APSTA;

  MutexGuard guard(mutex_);
  status_.mode = mode;
  status_.error = machine_.error();
  link_ = machine_.link();
  status_.setup_open = machine_.setup_open();
  update_scan();
  strcpy(status_.ssid, active != nullptr ? active->ssid : "");
  status_.ip[0] = '\0';
  if (has_address) ip4addr_ntoa_r(&address, status_.ip, sizeof status_.ip);
}

void Network::status(lanot_net_status_t* out) {
  {
    MutexGuard guard(mutex_);
    *out = status_;
  }
  wifi_ap_record_t ap;
  if (out->mode == LANOT_NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
}

void Network::link(lanot_net_link_t* out) {
  MutexGuard guard(mutex_);
  *out = describe_link(link_, now_ms(), Sdk::kEsp8266);
}

bool Network::setup_password(char* buffer, size_t size) {
  MutexGuard guard(mutex_);
  if (setup_password_[0] == '\0' || size < sizeof setup_password_) return false;
  strcpy(buffer, setup_password_);
  return true;
}

esp_err_t Network::request(Message::Type type) {
  Message message = {};
  message.type = type;
  return xQueueSend(queue_, &message, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

void Network::set_own_name(const char* own_name) {
  MutexGuard guard(mutex_);
  make_hostname(own_name, device_name_, status_.hostname);
}

esp_err_t Network::set_credentials(const Credentials& credentials) {
  MutexGuard guard(mutex_);
  const esp_err_t err = request(Message::Type::kSetCredentials);
  if (err == ESP_OK) pending_ = credentials;
  return err;
}

lanot_err_t Network::scan() {
  MutexGuard guard(mutex_);
  if (scan_.pending()) return LANOT_OK;
  lanot_err_t err = scan_.request();
  if (err != LANOT_OK) return err;
  err = request(Message::Type::kScan);
  if (err != ESP_OK) scan_.withdraw();
  return err;
}

lanot_err_t Network::network(size_t index, char (&name)[LANOT_NET_SSID_SIZE]) {
  MutexGuard guard(mutex_);
  const NetworkList* list = scan_.result();
  if (list == nullptr) return LANOT_ERR_INVALID_STATE;
  if (index >= list->size()) return LANOT_ERR_NOT_FOUND;
  strcpy(name, list->name(index));
  return LANOT_OK;
}

// --- Radio ---

void Network::notify(lanot_net_event_t event) {
  publish();
  if (event == LANOT_NET_EVENT_SETUP_CLOSED) ESP_LOGI(kTag, "the setup network is closed");
  if (callback_ != nullptr) callback_(callback_ctx_, event);
}

esp_err_t Network::start_radio() {
  if (radio_started_) return ESP_OK;
  const esp_err_t err = esp_wifi_start();
  radio_started_ = err == ESP_OK;
  if (radio_started_) apply_power_save();
  return err;
}

// Once for each start of the driver, which keeps it when the connection is lost and comes back.
void Network::apply_power_save() {
  if (power_save_ == LANOT_NET_POWER_SAVE_SDK) return;
  const bool off = power_save_ == LANOT_NET_POWER_SAVE_OFF;
  const bool min = power_save_ == LANOT_NET_POWER_SAVE_MIN;
  const char* const name = off ? "off" : min ? "min" : "max";
  const esp_err_t err = esp_wifi_set_ps(off ? WIFI_PS_NONE : min ? WIFI_PS_MIN_MODEM : WIFI_PS_MAX_MODEM);
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "power save stays as it is, %s was refused: %s", name, esp_err_to_name(err));
  } else if (!power_save_logged_) {
    power_save_logged_ = true;
    ESP_LOGI(kTag, "power save %s", name);
  }
}

// The random number generator needs the radio for its entropy, so this comes after esp_wifi_start().
esp_err_t Network::prepare_setup_password() {
  if (setup_password_[0] != '\0') return ESP_OK;
  RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), "esp_wifi_set_mode");
  RETURN_ON_ERROR(start_radio(), "esp_wifi_start");
  uint8_t random[kSetupPasswordLength];
  esp_fill_random(random, sizeof random);
  {
    MutexGuard guard(mutex_);
    make_setup_password(random, setup_password_);
  }

  nvs_handle_t nvs = 0;
  esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &nvs);
  if (err == ESP_OK) {
    err = nvs_set_str(nvs, kSetupKey, setup_password_);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
  }
  if (err != ESP_OK) ESP_LOGE(kTag, "the setup password changes at the next start (%s)", esp_err_to_name(err));
  return ESP_OK;
}

esp_err_t Network::configure_setup() {
  wifi_config_t config = {};
  const size_t length = strlen(status_.setup_ssid);
  memcpy(config.ap.ssid, status_.setup_ssid, length);
  config.ap.ssid_len = static_cast<uint8_t>(length);
  memcpy(config.ap.password, setup_password_, kSetupPasswordLength);
  config.ap.max_connection = kSetupMaxClients;
  config.ap.authmode = WIFI_AUTH_WPA2_PSK;  // the SDK has no WPA3 for its own network
  return esp_wifi_set_config(ESP_IF_WIFI_AP, &config);
}

void Network::set_radio(bool station, bool setup) {
  const wifi_mode_t mode = station ? (setup ? WIFI_MODE_APSTA : WIFI_MODE_STA) : (setup ? WIFI_MODE_AP : WIFI_MODE_NULL);
  if (mode == radio_mode_) return;
  const bool had_setup = radio_mode_ == WIFI_MODE_AP || radio_mode_ == WIFI_MODE_APSTA;

  esp_err_t err = ESP_OK;
  if (mode == WIFI_MODE_NULL) {
    err = esp_wifi_stop();
    radio_started_ = false;
  } else {
    if (setup) err = prepare_setup_password();
    if (err == ESP_OK) err = esp_wifi_set_mode(mode);
    if (err == ESP_OK && setup && !had_setup) err = configure_setup();
    if (err == ESP_OK) err = start_radio();
  }
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "cannot change the radio mode: %s", esp_err_to_name(err));
    return;  // radio_mode_ is unchanged, so the next call tries again
  }
  radio_mode_ = mode;
  if (setup && !had_setup) {
    // Straight to the serial console: a log handler may send log messages elsewhere.
    printf("\nWiFi setup network: %s\nWiFi setup password: %s\n\n", status_.setup_ssid, setup_password_);
    fflush(stdout);
  }
}

// DHCP sends the name, so another one counts from the next connection.
esp_err_t Network::apply_hostname() {
  char hostname[LANOT_NET_HOSTNAME_SIZE];
  {
    MutexGuard guard(mutex_);
    strcpy(hostname, status_.hostname);
  }
  return tcpip_adapter_set_hostname(TCPIP_ADAPTER_IF_STA, hostname);
}

bool Network::connect(const Credentials& credentials) {
  // Fails when the station has not started yet, and then on_event() does it
  (void)apply_hostname();
  wifi_config_t config = {};
  // Both may fill their field completely, without a terminating zero.
  memcpy(config.sta.ssid, credentials.ssid, strlen(credentials.ssid));
  memcpy(config.sta.password, credentials.password, strlen(credentials.password));
  // With a password, never join an open network or one with outdated encryption under the same name. The driver refuses
  // open ones (CONFIG_ESP8266_WIFI_CONNECT_OPEN_ROUTER_WHEN_PWD_IS_SET is off), handle() the others.
  needs_encryption_ = credentials.password[0] != '\0';
  refused_ = false;
  config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  config.sta.pmf_cfg.capable = true;
  esp_err_t err = esp_wifi_set_config(ESP_IF_WIFI_STA, &config);
  if (err == ESP_OK) err = esp_wifi_connect();
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "cannot connect: %s", esp_err_to_name(err));
    return false;
  }
  ESP_LOGI(kTag, "connecting to %s", credentials.ssid);
  return true;
}

void Network::disconnect() {
  const esp_err_t err = esp_wifi_disconnect();
  if (err != ESP_OK) ESP_LOGW(kTag, "esp_wifi_disconnect: %s", esp_err_to_name(err));
}

// One channel at a time, with a pause on the channel of the setup network in between: this driver has no setting for that,
// and it keeps the memory for what it found small.
bool Network::start_scan() {
  scan_channel_ = 1;
  return scan_channel();
}

bool Network::scan_channel() {
  wifi_scan_config_t config = {};
  config.channel = scan_channel_;
  const esp_err_t err = esp_wifi_scan_start(&config, false);
  if (err != ESP_OK) ESP_LOGW(kTag, "cannot scan channel %u: %s", scan_channel_, esp_err_to_name(err));
  return err == ESP_OK;
}

// What was found so far is the result.
void Network::stop_scan() {
  const esp_err_t err = esp_wifi_scan_stop();
  if (err != ESP_OK) ESP_LOGW(kTag, "esp_wifi_scan_stop: %s", esp_err_to_name(err));
  collect_scan();
}

// Also frees the memory that the driver has them in, which is why it asks for one when there is none to put them in.
void Network::collect_scan() {
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK || count == 0) return;
  wifi_ap_record_t* const records = new (std::nothrow) wifi_ap_record_t[count];
  if (records == nullptr) {
    wifi_ap_record_t record;
    count = 1;
    esp_wifi_scan_get_ap_records(&count, &record);
    return;
  }
  if (esp_wifi_scan_get_ap_records(&count, records) == ESP_OK) {
    MutexGuard guard(mutex_);
    for (uint16_t i = 0; i < count; ++i) scan_.add(reinterpret_cast<const char*>(records[i].ssid), records[i].rssi);
  }
  delete[] records;
}

void Network::store(const Credentials* credentials) {
  nvs_handle_t nvs = 0;
  esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &nvs);
  if (err == ESP_OK) {
    if (credentials != nullptr) {
      err = nvs_set_blob(nvs, kStationKey, credentials, sizeof *credentials);
    } else {
      err = nvs_erase_key(nvs, kStationKey);
      if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
  }
  if (err != ESP_OK) ESP_LOGE(kTag, "cannot store the WiFi credentials: %s", esp_err_to_name(err));
}

Network* g_network = nullptr;

}  // namespace
}  // namespace prometheus::net

using namespace prometheus::net;

extern "C" {

lanot_err_t lanot_net_start(const lanot_net_config_t* config) {
  static bool called = false;
  if (config == nullptr || config->device_name == nullptr) return LANOT_ERR_INVALID_ARG;
  if (called) return LANOT_ERR_INVALID_STATE;
  called = true;
  Network* network = new (std::nothrow) Network(*config);
  if (network == nullptr) return LANOT_ERR_NO_MEM;
  // On an error it is not deleted: event handlers may refer to it already.
  esp_err_t err = network->init();
  if (err != ESP_OK) return err;
  g_network = network;
  err = network->start();
  if (err != ESP_OK) g_network = nullptr;
  return err;
}

lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  if (status == nullptr) return LANOT_ERR_INVALID_ARG;
  if (g_network == nullptr) return LANOT_ERR_INVALID_STATE;
  g_network->status(status);
  return LANOT_OK;
}

lanot_err_t lanot_net_get_link(lanot_net_link_t* link) {
  if (link == nullptr) return LANOT_ERR_INVALID_ARG;
  if (g_network == nullptr) return LANOT_ERR_INVALID_STATE;
  g_network->link(link);
  return LANOT_OK;
}

lanot_err_t lanot_net_set_credentials(const char* ssid, const char* password) {
  Credentials credentials;
  if (!make_credentials(ssid, password, &credentials)) return LANOT_ERR_INVALID_ARG;
  return g_network != nullptr ? g_network->set_credentials(credentials) : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_net_set_own_name(const char* own_name) {
  if (g_network == nullptr) return LANOT_ERR_INVALID_STATE;
  g_network->set_own_name(own_name);
  return LANOT_OK;
}

lanot_err_t lanot_net_forget(void) {
  return g_network != nullptr ? g_network->request(Message::Type::kForget) : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_net_open_setup(void) {
  return g_network != nullptr ? g_network->request(Message::Type::kOpenSetup) : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_net_scan(void) { return g_network != nullptr ? g_network->scan() : LANOT_ERR_INVALID_STATE; }

lanot_err_t lanot_net_network(size_t index, char (*name)[LANOT_NET_SSID_SIZE]) {
  if (name == nullptr) return LANOT_ERR_INVALID_ARG;
  return g_network != nullptr ? g_network->network(index, *name) : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_net_setup_password(char* buffer, size_t size) {
  if (buffer == nullptr) return LANOT_ERR_INVALID_ARG;
  if (g_network == nullptr) return LANOT_ERR_INVALID_STATE;
  return g_network->setup_password(buffer, size) ? LANOT_OK : LANOT_ERR_NOT_FOUND;
}

}  // extern "C"
