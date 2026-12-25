#include "prometheus/local_events.hpp"

#include <cstdio>
#include <cstring>

#include "prometheus/args.hpp"
#include "prometheus/reply.hpp"
#include "prometheus/sink.hpp"

namespace prometheus {

namespace {

constexpr int32_t kDefaultInterval = 300;  // seconds, as in the Python version
constexpr int32_t kMinInterval = 5;        // a round takes 1 s, and 5 s when both sensors with a second chance use it
constexpr int32_t kMaxInterval = 24 * 60 * 60;

constexpr uint32_t kPollMs = 1000;      // how soon a new device is noticed
constexpr uint32_t kGreetingMs = 3000;  // how long the version is shown
constexpr uint32_t kPauseMs = 10;       // between two steps
constexpr uint32_t kRetryMs = 2000;     // a DHT may not be asked more often, and a CCS811 measures every second
// A thermometer may be a little slower than the datasheet says, and this costs nothing here
constexpr uint32_t kConversionMs = LANOT_DS18X20_CONVERSION_MS + 50;

// How long the QR code and the text of the setup network are shown in turn. A text from a client is replaced then too.
constexpr uint32_t kSetupMs = 10000;

constexpr int kQuietModules = 4;  // light modules around a QR code, from the standard
// Above and below a code with 2 pixels per module there is only room for this many pixels, out of 8
constexpr int kMinQuietPixels = 3;
constexpr size_t kBesideCode = 6;  // characters next to it

uint32_t g_interval_ms = 0;
bool g_show_setup = false;

lanot_err_t probe(const lanot_config_t* cfg, lanot_node_t*) {
  g_interval_ms = 0;
  int32_t interval = kDefaultInterval;
  const lanot_err_t error = lanot_config_int(cfg, "interval", &interval);
  if (error != LANOT_OK && error != LANOT_ERR_NOT_FOUND) return error;
  if (interval < kMinInterval || interval > kMaxInterval) return LANOT_ERR_INVALID_ARG;
  bool show_setup = true;
  const lanot_err_t setup_error = lanot_config_bool(cfg, "setup", &show_setup);
  if (setup_error != LANOT_OK && setup_error != LANOT_ERR_NOT_FOUND) return setup_error;
  g_show_setup = show_setup;
  g_interval_ms = static_cast<uint32_t>(interval) * 1000;
  return LANOT_OK;
}

const lanot_module_t kModule = {"LocalEvents", 1, LANOT_ABI_VERSION, probe, nullptr, nullptr, nullptr};

// The length of the word that starts here.
size_t word(const char* text) { return strcspn(text, " "); }

// The length of a number with fewer decimals, and without the point when there are none. Cuts, does not round.
size_t shorter(const char* number, size_t length, size_t decimals) {
  const char* point = static_cast<const char*>(memchr(number, '.', length));
  if (point == nullptr) return length;
  const size_t wanted = static_cast<size_t>(point - number) + (decimals > 0 ? 1 + decimals : 0);
  return wanted < length ? wanted : length;
}

// With a backslash before a backslash and what separates the fields.
void write_escaped(TextSink& sink, const char* text) {
  for (; *text != '\0'; ++text) {
    if (strchr("\\;,:\"", *text) != nullptr) sink.write("\\");
    sink.write(text, 1);
  }
}

// A QR code with its quiet zone. A display is dark where nothing is drawn, so the light modules are the ones that are lit:
// many cameras do not find a code with the colours swapped.
struct CodePicture {
  const QrCode* code;
  int scale;  // pixels per module
  int left;   // the quiet zone, in pixels
  int top;

  static bool lit(const void* ctx, int x, int y) {
    const CodePicture& self = *static_cast<const CodePicture*>(ctx);
    if (x < self.left || y < self.top) return true;  // before dividing, which rounds towards 0
    return !self.code->dark((x - self.left) / self.scale, (y - self.top) / self.scale);
  }
};

}  // namespace

size_t setup_network_text(const SetupNetwork& network, char* out, size_t size) {
  BufferSink sink(out, size);
  sink.write("WIFI:T:WPA;S:");  // WPA stands for all versions of it
  write_escaped(sink, network.name);
  sink.write(";P:");
  write_escaped(sink, network.password);
  sink.write(";;");
  return sink.overflowed() ? 0 : sink.length();
}

lanot_err_t register_local_events() {
  g_interval_ms = 0;
  return lanot_module_register(&kModule);
}

uint32_t local_events_interval() { return g_interval_ms; }

bool local_events_show_setup() { return g_show_setup; }

uint32_t LocalEvents::step() {
  // Every step looks up what it needs: a node can be removed by `rescan` whenever the lock is free.
  LockGuard guard(platform_);
  switch (step_) {
    case Step::kWait:
      return wait();
    case Step::kStartThermometer:
      return start_thermometer();
    case Step::kGas:
      return gas();
    case Step::kPressure:
      return pressure();
    case Step::kClock:
      return clock();
    case Step::kHumidity:
      return humidity();
    case Step::kThermometer:
      return thermometer();
    case Step::kShow:
      return show();
  }
  return kPollMs;
}

uint32_t LocalEvents::next(Step step) {
  step_ = step;
  tried_ = false;
  return kPauseMs;
}

// Without this, a sensor that somebody else has just used would be missing from the display until the next update.
bool LocalEvents::try_again(Result result, uint32_t* pause) {
  if (result != Result::kFailed || tried_) return false;
  tried_ = true;
  *pause = kRetryMs;
  return true;
}

Node* LocalEvents::find(const lanot_module_t& module) const {
  for (Node* node = root_.next(&root_); node != nullptr; node = node->next(&root_)) {
    // Not by name: a newer module can replace a driver, and keeps something else in its nodes
    if (node->commands() == module.commands) return node;
  }
  return nullptr;
}

// Runs a command of the first node of a class, and leaves what it answers in answer_.
LocalEvents::Result LocalEvents::ask(const char* class_name, const char* method) {
  Node* node = root_.next(&root_);
  while (node != nullptr && strcmp(node->class_name(), class_name) != 0) node = node->next(&root_);
  if (node == nullptr) return Result::kMissing;
  const lanot_command_t* command = node->commands();
  while (command != nullptr && command->name != nullptr && strcmp(command->name, method) != 0) ++command;
  if (command == nullptr || command->name == nullptr) return Result::kMissing;

  BufferSink sink(answer_, sizeof answer_);
  Reply reply(sink, ReplyFormat::kText);
  Args no_arguments;
  const lanot_err_t error = command->handler(node, &no_arguments, &reply);
  reply.finish();
  if (error != LANOT_OK || !reply.sent() || sink.overflowed()) return Result::kFailed;
  answer_[strcspn(answer_, "\r\n")] = '\0';
  return strcmp(answer_, "None") == 0 || strcmp(answer_, "timeout") == 0 ? Result::kFailed : Result::kOk;
}

void LocalEvents::add(int x, int y, const char* label, const char* value, size_t length) {
  if (count_ == kMaxLines) return;
  Line& line = lines_[count_++];
  line.x = static_cast<int16_t>(x);
  line.y = static_cast<int16_t>(y);
  // What does not fit is outside the display anyway
  const size_t labelled = strlen(label) < kMaxLine ? strlen(label) : kMaxLine - 1;
  const size_t room = kMaxLine - 1 - labelled;
  memcpy(line.text, label, labelled);
  memcpy(line.text + labelled, value, length < room ? length : room);
  line.text[labelled + (length < room ? length : room)] = '\0';
}

// Without any values it shows the version, so that a display that works is not dark.
lanot_err_t LocalEvents::draw(Node& display) {
  if (count_ == 0) {
    const char* version = platform_.info().server_version;
    add(0, 0, "v: ", version, strlen(version));
  }
  lanot_text_t texts[kMaxLines];
  for (size_t i = 0; i < count_; ++i) texts[i] = {lines_[i].x, lines_[i].y, lines_[i].text};
  return draw(display, nullptr, texts, count_);
}

lanot_err_t LocalEvents::draw(Node& display, const lanot_picture_t* picture, const lanot_text_t* texts, size_t count) {
  const lanot_err_t error = lanot_ssd1306_draw(&display, picture, texts, count);
  if (error != LANOT_OK && !display_failed_) lanot_log(LANOT_LOG_WARN, "the display does not answer");
  if (error == LANOT_OK && display_failed_) lanot_log(LANOT_LOG_INFO, "the display answers again");
  display_failed_ = error != LANOT_OK;
  return error;
}

void LocalEvents::encode_setup(const SetupNetwork& network) {
  char text[128];
  code_.encode(text, setup_network_text(network, text, sizeof text));
}

// Returns false when the code does not fit on the display. The password is next to it, for whoever types: that takes longer
// than the text is shown.
bool LocalEvents::draw_setup_code(Node& display, const SetupNetwork& network) {
  const int size = code_.size();
  if (size == 0) return false;  // the text was too long
  int width = 0;
  int height = 0;
  lanot_ssd1306_size(&display, &width, &height);
  CodePicture code;
  code.code = &code_;
  // With 1 pixel per module there is room for the whole quiet zone
  code.scale = 2 * size + 2 * kMinQuietPixels <= height ? 2 : 1;
  code.left = kQuietModules * code.scale;
  const int full = (size + 2 * kQuietModules) * code.scale;
  const int shown = full < height ? full : height;
  code.top = (shown - size * code.scale) / 2;
  if (code.top < kMinQuietPixels || full + static_cast<int>(8 * kBesideCode) > width) return false;
  const lanot_picture_t picture = {
      0, static_cast<int16_t>((height - shown) / 2), static_cast<int16_t>(full), static_cast<int16_t>(shown),
      CodePicture::lit, &code,
  };

  const int16_t x = static_cast<int16_t>(width - 8 * static_cast<int>(kBesideCode));
  const size_t password = strlen(network.password);
  char first[kBesideCode + 1];
  snprintf(first, sizeof first, "%.*s", static_cast<int>(kBesideCode), network.password);
  const lanot_text_t texts[] = {
      {x, 0, "Scan,"},  {x, 10, "or use"}, {x, 20, "pass-"},
      {x, 30, "word:"}, {x, 40, first},    {x, 50, password > kBesideCode ? network.password + kBesideCode : ""},
  };
  // Half a password would be worse than none
  draw(display, &picture, texts, password <= 2 * kBesideCode ? sizeof texts / sizeof texts[0] : 1);
  return true;
}

void LocalEvents::draw_setup_text(Node& display, const SetupNetwork& network) {
  // 16 characters fit on a line, and a name can have 32
  const size_t length = strlen(network.name);
  const lanot_text_t texts[] = {
      {0, 0, "WiFi setup:"}, {0, 10, network.name},     {0, 20, length > 16 ? network.name + 16 : ""},
      {0, 30, "Password:"},  {0, 40, network.password}, {0, 50, network.address},
  };
  draw(display, nullptr, texts, sizeof texts / sizeof texts[0]);
}

// True while the display belongs to the setup network: no sensor values then.
bool LocalEvents::show_setup(Node& display, uint32_t now) {
  if (setup_ == nullptr) return false;
  SetupNetwork network = {};
  if (setup_(&network)) {
    if (setup_shown_ && tree_generation() == generation_ && now - started_ < kSetupMs) return true;
    const bool text_next = setup_shown_ && setup_code_;
    // Only once, because it takes about as long as sending a picture. The name and password stay the same while it is open.
    if (!setup_shown_) encode_setup(network);
    setup_shown_ = true;  // also after an error, which may have come after the picture
    setup_code_ = !text_next && draw_setup_code(display, network);
    if (!setup_code_) draw_setup_text(display, network);
    generation_ = tree_generation();
    started_ = now;
    return true;
  }
  if (!setup_shown_) return false;
  // At once and not after the sensors, so that the password is gone. Until that has worked, nothing else is drawn.
  count_ = 0;
  if (draw(display) != LANOT_OK) return true;
  setup_shown_ = false;
  greeted_ = true;
  pause_ = 0;
  return false;
}

uint32_t LocalEvents::wait() {
  Node* display = find(lanot_ssd1306_module);
  if (display == nullptr) {
    pause_ = 0;  // an update as soon as there is one
    return kPollMs;
  }
  const uint32_t now = lanot_millis();
  if (show_setup(*display, now)) return kPollMs;
  if (!greeted_) {
    greeted_ = true;
    count_ = 0;
    draw(*display);
    generation_ = tree_generation();
    started_ = now;
    pause_ = kGreetingMs;
    return kPollMs;
  }
  const uint32_t passed = now - started_;
  // `rescan` has added or removed something
  const bool changed = tree_generation() != generation_;
  if (!changed && passed < pause_) return pause_ - passed < kPollMs ? pause_ - passed : kPollMs;

  generation_ = tree_generation();
  started_ = now;
  pause_ = interval_ms_;
  count_ = 0;
  has_altitude_ = false;
  return next(Step::kStartThermometer);
}

// First, so that the others are read while it measures.
uint32_t LocalEvents::start_thermometer() {
  Node* thermometers = find(lanot_ds18x20_module);
  converting_ = thermometers != nullptr;
  // An error shows when it is read
  if (converting_) lanot_ds18x20_start(thermometers);
  converted_ = lanot_millis();
  return next(Step::kGas);
}

// "400 0"
uint32_t LocalEvents::gas() {
  const Result result = ask("Ccs811", "value");
  uint32_t pause = 0;
  if (try_again(result, &pause)) return pause;
  if (result == Result::kOk) {
    const size_t length = word(answer_);
    add(0, 0, "eCO2 ppm ", answer_, length);
    const char* rest = answer_ + length + strspn(answer_ + length, " ");
    add(0, 10, "TVOC ppb ", rest, word(rest));
  }
  return next(Step::kPressure);
}

// "25.080000 100656.000000 55.846825"
uint32_t LocalEvents::pressure() {
  if (ask("Bmp280", "value") == Result::kOk) {
    const char* text = answer_;
    add(0, 20, "temp ", text, shorter(text, word(text), 2));
    text += word(text);
    text += strspn(text, " ");
    add(0, 30, "pres ", text, shorter(text, word(text), 0));
    text += word(text);
    text += strspn(text, " ");
    add(0, 40, "alt ", text, shorter(text, word(text), 0));
    has_altitude_ = true;
  }
  return next(Step::kClock);
}

// "2026-12-24T12:00:00Z"
uint32_t LocalEvents::clock() {
  if (ask("DS1307", "value") == Result::kOk) {
    const char* time = strchr(answer_, 'T');
    // The Python version draws the time on top of the altitude. Both fit on the line.
    if (time != nullptr) add(has_altitude_ ? 64 : 0, 40, "", time + 1, strcspn(time + 1, "Z"));
  }
  return next(Step::kHumidity);
}

// "23c40" from a DHT11 and "23.4c40.1" from a DHT22
uint32_t LocalEvents::humidity() {
  Result result = ask("Dht11", "value");
  if (result == Result::kMissing) result = ask("Dht22", "value");
  uint32_t pause = 0;
  if (try_again(result, &pause)) return pause;
  const char* separator = result == Result::kOk ? strchr(answer_, 'c') : nullptr;
  if (separator != nullptr) {
    const char* percent = separator + 1;
    const size_t whole = shorter(answer_, static_cast<size_t>(separator - answer_), 0);
    char text[kMaxLine];
    const int length = snprintf(text, sizeof text, "%.*sC %.*s%%", static_cast<int>(whole), answer_,
                                static_cast<int>(shorter(percent, strlen(percent), 0)), percent);
    if (length > 0) add(0, 50, "", text, strlen(text));
  }
  return next(Step::kThermometer);
}

uint32_t LocalEvents::thermometer() {
  Node* thermometers = converting_ ? find(lanot_ds18x20_module) : nullptr;
  if (thermometers == nullptr) return next(Step::kShow);
  const uint32_t passed = lanot_millis() - converted_;
  if (passed < kConversionMs) return kConversionMs - passed;

  // Only the first one, since there is no room for more
  char text[LANOT_DS18X20_TEXT_SIZE];
  if (lanot_ds18x20_read(thermometers, 0, text) != LANOT_OK) strcpy(text, "timeout");
  // After the text of the DHT when that is long, such as -10C 100%
  int x = 60;
  if (count_ > 0 && lines_[count_ - 1].y == 50) {
    const int end = 8 * static_cast<int>(strlen(lines_[count_ - 1].text)) + 4;
    if (end > x) x = end;
  }
  add(x, 50, "", text, strlen(text));
  return next(Step::kShow);
}

uint32_t LocalEvents::show() {
  Node* display = find(lanot_ssd1306_module);
  if (display != nullptr) draw(*display);
  return next(Step::kWait);
}

}  // namespace prometheus
