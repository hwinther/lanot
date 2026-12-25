// Shows the sensor values on the display now and then: LocalEvents in the Python version. And how to join the setup
// network, while that is open.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "lanot/lanot_drivers.h"
#include "prometheus/node.hpp"
#include "prometheus/platform.hpp"
#include "prometheus/qr.hpp"

namespace prometheus {

// Registers the module "LocalEvents". It adds no node, so clients do not see it; it only takes the options of its section
// in the configuration. Call it before the configuration is loaded.
lanot_err_t register_local_events();
// Milliseconds between two updates, from the configuration that was loaded. 0 when it has no such section, or one that
// is turned off or wrong.
uint32_t local_events_interval();
// Whether the setup network may be shown, from the same section.
bool local_events_show_setup();

// What someone needs to join the setup network. A password goes from here to the display and nowhere else.
struct SetupNetwork {
  char name[33];
  char password[17];  // one line on the display
  char address[17];
};
// Fills it in and returns true while the setup network is open. Called with the core lock, so it must not take that.
using SetupSource = bool (*)(SetupNetwork* out);

// The text of a QR code that makes a phone join the network. Returns its length, or 0 when it does not fit in `size`. With
// 128 bytes it always does.
size_t setup_network_text(const SetupNetwork& network, char* out, size_t size);

// The work, cut into steps that take the core lock for one device at a time. Commands from clients run between them.
class LocalEvents {
 public:
  // `setup` is nullptr when the setup network is not to be shown.
  LocalEvents(Platform& platform, Node& root, uint32_t interval_ms, SetupSource setup = nullptr)
      : platform_(platform), root_(root), interval_ms_(interval_ms), setup_(setup) {}
  LocalEvents(const LocalEvents&) = delete;
  LocalEvents& operator=(const LocalEvents&) = delete;

  // Does the next step and returns how many milliseconds to wait before the one after it. Never 0, so that a waiting
  // task gets the lock. Call it without the lock, always from the same task.
  uint32_t step();

 private:
  // In this order. A step for a device that is not connected does nothing.
  enum class Step : uint8_t { kWait, kStartThermometer, kGas, kPressure, kClock, kHumidity, kThermometer, kShow };
  enum class Result : uint8_t { kMissing, kFailed, kOk };

  static constexpr size_t kMaxLine = 17;  // what fits on a display of 128 pixels, and the terminating zero
  struct Line {
    int16_t x;
    int16_t y;
    char text[kMaxLine];
  };
  static constexpr size_t kMaxLines = 8;

  uint32_t wait();
  bool show_setup(Node& display, uint32_t now);
  void encode_setup(const SetupNetwork& network);
  bool draw_setup_code(Node& display, const SetupNetwork& network);
  void draw_setup_text(Node& display, const SetupNetwork& network);
  uint32_t start_thermometer();
  uint32_t gas();
  uint32_t pressure();
  uint32_t clock();
  uint32_t humidity();
  uint32_t thermometer();
  uint32_t show();

  uint32_t next(Step step);
  bool try_again(Result result, uint32_t* pause);
  Node* find(const lanot_module_t& module) const;
  Result ask(const char* class_name, const char* method);
  void add(int x, int y, const char* label, const char* value, size_t length);
  lanot_err_t draw(Node& display);
  lanot_err_t draw(Node& display, const lanot_picture_t* picture, const lanot_text_t* texts, size_t count);

  Platform& platform_;
  Node& root_;
  const uint32_t interval_ms_;
  const SetupSource setup_;

  Step step_ = Step::kWait;
  bool greeted_ = false;
  bool tried_ = false;       // the device of this step has failed once
  bool converting_ = false;
  bool has_altitude_ = false;
  bool display_failed_ = false;
  bool setup_shown_ = false;  // the display has, or may have, the password of the setup network
  bool setup_code_ = false;   // the QR code was drawn last, so the text is next
  QrCode code_;               // how to join the setup network, made each time that opens
  uint32_t started_ = 0;     // when the last update began
  uint32_t pause_ = 0;       // from then to the next one
  uint32_t converted_ = 0;   // when the thermometers began to measure
  uint32_t generation_ = 0;  // of the node tree at the last update

  char answer_[64] = {};
  Line lines_[kMaxLines] = {};
  size_t count_ = 0;
};

}  // namespace prometheus
