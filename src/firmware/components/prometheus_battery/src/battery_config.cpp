#include "prometheus/battery_config.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace prometheus {

namespace {

constexpr int32_t kMaxHoldS = 3600;

// Reads the options and remembers the first thing that is wrong.
class Loader {
 public:
  Loader(const DeviceConfig& device, const BoardProfile& board, const ChipPins& chip, BatteryConfigError& error)
      : device_(device), board_(board), chip_(chip), error_(error) {
    error_.message[0] = '\0';
  }

  bool load(BatteryConfig& out) {
    out = {};
    out.battery_gpio = kNoPin;
    out.climate_section = -1;
    out.sda = out.scl = kNoPin;
    return header(out) && antenna(out) && sections(out);
  }

 private:
  __attribute__((format(printf, 2, 3))) bool fail(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error_.message, sizeof error_.message, format, arguments);
    va_end(arguments);
    return false;
  }

  // The bridge splits a message on the underscores and makes MQTT topics from the parts, where + # and / mean something.
  bool message_part(const char* what, const char* text) {
    if (*text == '\0' || strlen(text) >= kMaxName) {
      return fail("%s has to have 1 to %u characters", what, static_cast<unsigned>(kMaxName - 1));
    }
    for (const char* p = text; *p != '\0'; ++p) {
      const char c = *p;
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') continue;
      if (c == '_') return fail("%s \"%s\" has an underscore, which the bridge splits messages on", what, text);
      return fail("%s \"%s\" can only have letters, digits and -", what, text);
    }
    return true;
  }

  // *value is left alone when the option is missing.
  bool number(const char* section, const char* key, const char* text, int32_t min, int32_t max, int32_t* value) {
    if (text == nullptr) return true;
    int32_t parsed = 0;
    if (!parse_int(text, &parsed) || parsed < min || parsed > max) {
      return fail("%s: %s has to be a number from %d to %d", section, key, static_cast<int>(min),
                  static_cast<int>(max));
    }
    *value = parsed;
    return true;
  }

  bool take(const char* user, int gpio) {
    if (gpio >= 64 || (used_ >> gpio & 1) != 0) return fail("%s: GPIO %d is used twice", user, gpio);
    used_ |= uint64_t{1} << gpio;
    return true;
  }

  // The option `pin` of a section.
  bool pin(size_t section, uint64_t allowed, const char* need, int* gpio) {
    const char* name = device_.module_name(section);
    const char* logical = device_.module_option(section, "pin");
    if (logical == nullptr) return fail("%s: pin is not set", name);
    if (board_.find(logical, gpio) != LANOT_OK) return fail("%s: board %s has no pin %s", name, board_.name(), logical);
    if (*gpio >= 64 || (allowed >> *gpio & 1) == 0) return fail("%s: GPIO %d cannot %s", name, *gpio, need);
    return take(name, *gpio);
  }

  bool header(BatteryConfig& out) {
    out.room = device_.get("room");
    if (out.room == nullptr) return fail("room is not set");
    if (!message_part("room", out.room)) return false;
    int32_t heartbeat = 1800;
    int32_t awake = 0;
    if (!number("device", "heartbeat", device_.get("heartbeat"), 10, 86400, &heartbeat) ||
        !number("device", "awake", device_.get("awake"), 0, 60000, &awake)) {
      return false;
    }
    out.heartbeat_s = static_cast<uint32_t>(heartbeat);
    out.awake_ms = static_cast<uint32_t>(awake);
    const char* pull_down = device_.get("pull_down");
    if (pull_down != nullptr && !parse_bool(pull_down, &out.pull_down)) return fail("pull_down is not true or false");
    return true;
  }

  // A property of the board, so it comes from the profile alone.
  bool antenna(BatteryConfig& out) {
    out.antenna_enable = out.antenna_select = kNoPin;
    const bool enable = board_.find("antenna.enable", &out.antenna_enable) == LANOT_OK;
    const bool select = board_.find("antenna.select", &out.antenna_select) == LANOT_OK;
    if (enable != select) return fail("board %s has only one of antenna.enable and antenna.select", board_.name());
    return !enable || (take("antenna.enable", out.antenna_enable) && take("antenna.select", out.antenna_select));
  }

  bool bridge(size_t section, BatteryConfig& out) {
    if (has_bridge_) return fail("there is more than one [Bridge]");
    has_bridge_ = true;
    const char* text = device_.module_option(section, "address");
    unsigned bytes[kBridgeAddressSize] = {};
    char rest = '\0';
    if (text == nullptr || strlen(text) != 17 ||
        sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%c", &bytes[0], &bytes[1], &bytes[2], &bytes[3], &bytes[4], &bytes[5],
               &rest) != kBridgeAddressSize) {
      return fail("Bridge: address has to look like 00:11:22:33:44:55");
    }
    unsigned any = 0;
    for (size_t i = 0; i < kBridgeAddressSize; ++i) {
      out.bridge[i] = static_cast<uint8_t>(bytes[i]);
      any |= bytes[i];
    }
    if (any == 0) return fail("Bridge: address is still the placeholder, put the MAC address of the bridge there");
    // Nobody acknowledges those, so every message would seem to arrive
    if ((bytes[0] & 1) != 0) return fail("Bridge: address is for a group, not for one device");
    int32_t channel = 1;
    if (!number("Bridge", "channel", device_.module_option(section, "channel"), 1, 13, &channel)) return false;
    out.channel = static_cast<uint8_t>(channel);
    return true;
  }

  bool sensor(size_t section, SensorConfig sensor, BatteryConfig& out) {
    if (out.sensor_count == kMaxSensors) return fail("more than %u sensors", static_cast<unsigned>(kMaxSensors));
    sensor.source = device_.module_name(section);
    if (!pin(section, chip_.wake, "wake this chip from deep sleep", &sensor.gpio)) return false;
    out.sensors[out.sensor_count++] = sensor;
    return true;
  }

  bool contact(size_t section, BatteryConfig& out) {
    return sensor(section, {nullptr, "closed", "open", SENSOR_LEVEL, kNoPin, 0}, out);
  }

  bool motion(size_t section, BatteryConfig& out) {
    int32_t hold = 60;
    if (!number(device_.module_name(section), "hold", device_.module_option(section, "hold"), 0, kMaxHoldS, &hold)) {
      return false;
    }
    return sensor(section, {nullptr, "on", "off", hold > 0 ? SENSOR_MOTION : SENSOR_LEVEL, kNoPin, hold * INT64_C(1000000)},
                  out);
  }

  bool light_switch(size_t section, BatteryConfig& out) {
    const char* mode = device_.module_option(section, "mode");
    if (mode == nullptr) mode = "button";
    const bool button = strcmp(mode, "button") == 0;
    if (!button && strcmp(mode, "level") != 0) {
      return fail("%s: mode is not button or level", device_.module_name(section));
    }
    return sensor(section, {nullptr, "on", "off", button ? SENSOR_BUTTON : SENSOR_LEVEL, kNoPin, 0}, out);
  }

  bool battery(size_t section, BatteryConfig& out) {
    if (out.battery_gpio != kNoPin) return fail("there is more than one [Battery]");
    out.battery_source = device_.module_name(section);
    out.battery_divider_permille = 2000;
    return number(out.battery_source, "divider", device_.module_option(section, "divider"), 1000, 100000,
                  &out.battery_divider_permille) &&
           pin(section, chip_.analog, "measure a voltage", &out.battery_gpio);
  }

  bool climate(size_t section, BatteryConfig& out) {
    if (out.climate_section >= 0) return fail("there is more than one [Hdc1080]");
    if (board_.find("i2c0.sda", &out.sda) != LANOT_OK || board_.find("i2c0.scl", &out.scl) != LANOT_OK) {
      return fail("%s: board %s has no I2C pins", device_.module_name(section), board_.name());
    }
    out.climate_section = static_cast<int>(section);
    return take("i2c0.sda", out.sda) && take("i2c0.scl", out.scl);
  }

  // The same name and `url` as on the always-on nodes. prometheus_ota checks the rest of the URL.
  bool updates(size_t section, BatteryConfig& out) {
    const char* name = device_.module_name(section);
    if (out.update_url != nullptr) return fail("there is more than one [Ota]");
    out.update_url = device_.module_option(section, "url");
    if (out.update_url == nullptr) return fail("%s: url is not set", name);
    if (strncmp(out.update_url, "https://", 8) != 0) return fail("%s: url has to start with https://", name);
    int32_t listen = 50;
    int32_t pause = 86400;
    out.min_battery_mv = 3600;
    if (!number(name, "listen", device_.module_option(section, "listen"), 5, 1000, &listen) ||
        !number(name, "pause", device_.module_option(section, "pause"), 60, 2592000, &pause) ||
        !number(name, "min_battery", device_.module_option(section, "min_battery"), 0, 100000, &out.min_battery_mv)) {
      return false;
    }
    out.listen_ms = static_cast<uint32_t>(listen);
    out.update_pause_s = static_cast<uint32_t>(pause);
    const char* text = device_.module_option(section, "allow_unsigned_images");
    if (text != nullptr && !parse_bool(text, &out.allow_unsigned_images)) {
      return fail("%s: allow_unsigned_images is not true or false", name);
    }
    return true;
  }

  bool sections(BatteryConfig& out) {
    struct Type {
      const char* name;
      bool (Loader::*load)(size_t section, BatteryConfig& out);
      bool in_messages;  // the name of the section is the middle part of a message
    };
    static constexpr Type kTypes[] = {
        {"Bridge", &Loader::bridge, false},       {"Contact", &Loader::contact, true},
        {"Motion", &Loader::motion, true},        {"Switch", &Loader::light_switch, true},
        {"Battery", &Loader::battery, true},      {"Hdc1080", &Loader::climate, false},
        {"Ota", &Loader::updates, false},
    };
    for (size_t i = 0; i < device_.module_count(); ++i) {
      if (!device_.module_enabled(i)) continue;
      const Type* found = nullptr;
      for (const Type& type : kTypes) {
        if (strcmp(type.name, device_.module_type(i)) == 0) found = &type;
      }
      if (found == nullptr) return fail("a sleeping node has no module %s", device_.module_type(i));
      if (found->in_messages && !message_part("section name", device_.module_name(i))) return false;
      if (found->in_messages && strcmp(device_.module_name(i), kFirmwareSource) == 0) {
        return fail("the name %s is taken, the node reports its version with it", kFirmwareSource);
      }
      if (!(this->*found->load)(i, out)) return false;
    }
    if (!has_bridge_) return fail("there is no [Bridge]");
    if (out.update_url != nullptr && out.min_battery_mv > 0 && out.battery_gpio == kNoPin) {
      return fail("[Ota] needs a [Battery], or min_battery = 0 to update whatever the battery has");
    }
    if (out.sensor_count == 0 && out.battery_gpio == kNoPin && out.climate_section < 0) {
      return fail("there is nothing to report: no sensor, no battery");
    }
    return true;
  }

  const DeviceConfig& device_;
  const BoardProfile& board_;
  const ChipPins& chip_;
  BatteryConfigError& error_;
  uint64_t used_ = 0;
  bool has_bridge_ = false;
};

}  // namespace

lanot_err_t load_battery_config(const DeviceConfig& device, const BoardProfile& board, const ChipPins& chip,
                                BatteryConfig* out, BatteryConfigError* error) {
  return Loader(device, board, chip, *error).load(*out) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
}

int load_first_config(const char* const* texts, size_t count, const BoardProfile& board, const ChipPins& chip,
                      DeviceConfig* device, BatteryConfig* out, BatteryConfigError* errors) {
  for (size_t i = 0; i < count; ++i) {
    errors[i].message[0] = '\0';
    if (texts[i] == nullptr || *texts[i] == '\0') continue;
    ConfigError problem = {};
    if (device->parse(texts[i], strlen(texts[i]), &problem) != LANOT_OK) {
      snprintf(errors[i].message, sizeof errors[i].message, "line %u: %s", static_cast<unsigned>(problem.line),
               problem.message);
      continue;
    }
    if (load_battery_config(*device, board, chip, out, &errors[i]) == LANOT_OK) return static_cast<int>(i);
  }
  return -1;
}

}  // namespace prometheus
