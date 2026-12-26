// A sleeping node that is updated: what it asks the bridge, when it stays awake, and whether a new image is kept. The
// bridge here makes and checks its MACs with OpenSSL and not with the code of the node. The node itself
// is in fake_node.hpp.
#include <memory>
#include <set>

#include "fake_node.hpp"

namespace {

// The examples in docs/battery-node.md, made with another implementation.
void test_format() {
  uint8_t key[kDeviceKeySize];
  for (size_t i = 0; i < sizeof key; ++i) key[i] = static_cast<uint8_t>(i);
  uint8_t random[kNonceSize];
  for (size_t i = 0; i < sizeof random; ++i) random[i] = static_cast<uint8_t>(i * 0x11);
  NodeNonce nonce;
  nonce.set(random);
  CHECK_STR(nonce.text, "00112233445566778899aabbccddeeff");
  const NodeIdentity node = {kNodeId, "xiao-esp32c6", "v1.2.3"};
  char message[kMaxNodeMessage + 1];
  const size_t length = write_question(key, node, "office", nonce, message);
  CHECK_STR(std::string(message, length),
            "lanot1 ask office xiao-esp32c6 v1.2.3 00112233445566778899aabbccddeeff "
            "2dfb97eebedf882350296e4587adc9a66dde4a5e10148de9a2eb9f77eb95fd9f");

  NodeAnswer answer;
  const std::string none = "lanot1 none 00e991c592b9a1326bf9ce963bf3a765fc9d705911d0813937ae8c115441935f";
  const std::string update = "lanot1 update v1.3.0 f8d1654b716818bd0e7e4f0cdb482122e3e86d53b4dfd83058a20aa7741fa4a1";
  CHECK(read_answer(key, node, nonce, none.data(), none.size(), &answer) && !answer.update);
  CHECK(read_answer(key, node, nonce, update.data(), update.size(), &answer) && answer.update);
  CHECK_STR(answer.version, "v1.3.0");
  // Every single changed, missing or added character
  for (const std::string& good : {none, update}) {
    for (size_t i = 0; i < good.size(); ++i) {
      std::string bad = good;
      bad[i] = bad[i] == '0' ? '1' : '0';
      CHECK(!read_answer(key, node, nonce, bad.data(), bad.size(), &answer));
      CHECK(!read_answer(key, node, nonce, good.data(), i, &answer));
    }
    for (const char* more : {" ", "0", " 0"}) {
      const std::string longer = good + more;
      CHECK(!read_answer(key, node, nonce, longer.data(), longer.size(), &answer));
    }
  }

  // The longest one fits into the smallest ESP-NOW message, and none has an underscore for the bridge to split at
  const std::string name(kMaxName - 1, '_');
  const std::string version(kVersionSize - 1, '_');
  const std::string room(kMaxName - 1, 'r');
  const NodeIdentity longest = {kNodeId, name.c_str(), version.c_str()};
  const size_t most = write_question(key, longest, room.c_str(), nonce, message);
  CHECK_EQ(most, size_t{11 + 24 + 24 + 33 + 33 + 64});
  CHECK(strchr(message, '_') == nullptr);
  char word[8];
  copy_word("a b_\"/", word, sizeof word);
  CHECK_STR(word, "a-b---");
  copy_word("", word, sizeof word);
  CHECK_STR(word, "-");
  copy_word("123456789", word, sizeof word);
  CHECK_STR(word, "1234567");
}

// A bridge that has never heard of questions, such as the MicroPython one.
void test_no_answer() {
  Chip chip;
  chip.answers = false;
  CHECK_STR(chip.run(), std::string(kReport) + "v1.0.0");
  CHECK_EQ(chip.questions.size(), size_t{1});
  CHECK_EQ(chip.room.listened_us, int64_t{50000});  // the whole window and no more
  CHECK_EQ(chip.state.backoff_s, 0u);               // it counts as delivered
  CHECK_EQ(chip.plan.wake_at_us - chip.room.clock_us > 1700 * kSecond, true);
  CHECK(!chip.room.random_with_radio_off);

  // Messages between two heartbeats are as before
  chip.room.change(100, kDoor, true);
  CHECK_STR(chip.next(), "office_door_closed");
  CHECK_EQ(chip.questions.size(), size_t{0});
  CHECK_EQ(chip.room.listened_us, int64_t{0});
  chip.next();
  CHECK_EQ(chip.questions.size(), size_t{1});
  // Nor does a flood make the window longer
  chip.forged = [](const std::string&) {
    std::vector<std::pair<int64_t, std::string>> flood;
    for (int i = 0; i < 1000; ++i) flood.push_back({i * 100, i % 2 == 0 ? "lanot1 update v9 0" : std::string(300, 'x')});
    return flood;
  };
  chip.next();
  CHECK_EQ(chip.room.listened_us, int64_t{50000});
  CHECK_EQ(chip.update_hal.joins, 0);
  CHECK_EQ(std::set<std::string>(chip.nonces.begin(), chip.nonces.end()).size(), chip.nonces.size());

  // A question that nobody has acknowledged gets no answer either
  Chip unheard;
  unheard.forged = [&](const std::string&) {
    unheard.room.answers_lost = true;
    return std::vector<std::pair<int64_t, std::string>>{};
  };
  unheard.run();
  CHECK_EQ(unheard.questions.size(), size_t{1});
  CHECK_EQ(unheard.room.listened_us, int64_t{0});
  CHECK_EQ(unheard.state.backoff_s, 0u);

  // A window of its own length, and an answer just inside and just outside of it
  Chip other(std::string(kBase) + kOta + "listen = 20\n");
  other.offer = "v1.1.0";
  other.answer_after_us = 20000;
  other.run();
  CHECK_EQ(other.room.listened_us, int64_t{20000});
  CHECK_EQ(other.update_hal.joins, 0);
  other.answer_after_us = 19999;
  other.next();
  CHECK_EQ(other.update_hal.joins, 1);
}

void test_nothing_waits() {
  Chip chip;
  chip.run();
  CHECK_EQ(chip.room.listened_us, int64_t{5000});  // the answer ends the window
  CHECK_EQ(chip.update_hal.joins, 0);
  CHECK_EQ(chip.update_hal.saves, 0);

  // Without what it takes, nothing is asked and the radio is not on for longer
  Chip plain{std::string(kBase)};
  Chip no_key;
  no_key.flash.key.clear();
  Chip unsigned_images;
  unsigned_images.update_hal.has_public_key = false;
  for (Chip* one : {&plain, &no_key, &unsigned_images}) {
    core_init(&one->platform, &one->hal);
    CHECK_STR(one->run(), std::string(kReport) + "v1.0.0");
    CHECK_EQ(one->questions.size(), size_t{0});
    CHECK_EQ(one->room.listened_us, int64_t{0});
  }
  Chip allowed(std::string(kBase) + kOta + "allow_unsigned_images = true\n");
  allowed.update_hal.has_public_key = false;
  allowed.run();
  CHECK_EQ(allowed.questions.size(), size_t{1});
}

void test_update_and_confirm() {
  Chip chip;
  chip.run();
  chip.offer = "v1.1.0";
  // The report of the old image, and all of it again from the new one
  CHECK_STR(chip.next(), std::string(kReport) + "v1.0.0 " + kReport + "v1.1.0");
  CHECK_EQ(chip.restarts, 1);
  CHECK_EQ(chip.update_hal.joins, 1);
  CHECK_STR(chip.update_hal.url, "https://example.com/{board}.ota.bin");
  CHECK_STR(chip.flash.running, "v1.1.0");
  CHECK(chip.flash.trial == Flash::Trial::kNone);
  CHECK(!chip.state.update.on_trial);
  CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 0);
  CHECK_EQ(chip.state.backoff_s, 0u);
  // A reset does not go back any more
  chip.reset(false);
  chip.run();
  CHECK_STR(chip.flash.running, "v1.1.0");
  chip.pass(3 * kDay);
  CHECK_EQ(chip.update_hal.joins, 1);
}

// Every answer that is not for this question to this node.
void test_forged() {
  Chip chip;
  const std::string key = chip.flash.key;
  chip.offer = "v1.1.0";
  std::string old_answer;
  chip.forged = [&](const std::string& nonce) {
    old_answer = update_to("v1.1.0", key, kNodeId, nonce);
    return std::vector<std::pair<int64_t, std::string>>{{60000, old_answer}};  // too late, and recorded by someone
  };
  chip.run();
  CHECK_EQ(chip.update_hal.joins, 0);

  const std::function<std::string(const std::string&)> forgeries[] = {
      [&](const std::string&) { return old_answer; },
      [&](const std::string& nonce) { return update_to("v1.1.0", test_key(2), kNodeId, nonce); },
      [&](const std::string& nonce) { return update_to("v1.1.0", key, "a0b1c2d3e4f6", nonce); },
      [&](const std::string& nonce) { return "lanot1 update v1.2.0" + update_to("v1.1.0", key, kNodeId, nonce).substr(20); },
      [&](const std::string& nonce) { return "lanot1 update v1.1.0" + no_update(key, kNodeId, nonce).substr(11); },
      // A signed command, should the owner have sent one with the same words
      [&](const std::string& nonce) { return "lanot1 update v1.1.0 " + mac(key, {"lanot1", "update", kNodeId, nonce, "v1.1.0"}); },
      [&](const std::string&) { return "lanot1 update v1.1.0 " + std::string(64, '0'); },
      [&](const std::string&) { return std::string("lanot1 update v1.1.0"); },
      [&](const std::string&) { return chip.questions.back(); },
  };
  for (const auto& forgery : forgeries) {
    chip.forged = [&](const std::string& nonce) {
      return std::vector<std::pair<int64_t, std::string>>{{1000, forgery(nonce)}};
    };
    chip.next();
    CHECK_EQ(chip.questions.size(), size_t{1});
    CHECK_EQ(chip.room.listened_us, int64_t{50000});
    CHECK_EQ(chip.update_hal.joins, 0);
    CHECK_EQ(chip.update_hal.saves, 0);
  }
  // A false one first does not keep the real one out
  chip.forged = [&](const std::string& nonce) {
    return std::vector<std::pair<int64_t, std::string>>{{1000, forgeries[1](nonce)},
                                                        {2000, update_to("v1.1.0", key, kNodeId, nonce)}};
  };
  chip.next();
  CHECK_EQ(chip.update_hal.joins, 1);
}

// Seconds from one attempt to the next, while `offer` waits all the time.
int64_t until_next_attempt(Chip& chip) {
  const int before = chip.update_hal.joins;
  const int64_t start = chip.room.clock_us;
  while (chip.update_hal.joins == before && chip.room.clock_us - start < 100 * kDay * kSecond) chip.next();
  return (chip.room.clock_us - start) / kSecond;
}

void test_attempt_limit() {
  for (const bool join_fails : {true, false}) {
    Chip chip;
    chip.offer = "v1.1.0";
    if (join_fails) {
      chip.update_hal.join_error = "the WiFi network was not found";
    } else {
      chip.update_hal.install_error = "the image is for another board: other, not test";
    }
    CHECK_STR(chip.run(), std::string(kReport) + "v1.0.0");
    CHECK_EQ(chip.update_hal.joins, 1);
    CHECK_EQ(chip.update_hal.downloads, join_fails ? 0 : 1);
    CHECK_EQ(chip.restarts, 0);  // it sleeps, and goes on as before
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 1);
    // Then a day, 2, 4, 8, 16, 32 and no longer than that. A heartbeat is the first chance
    for (const int days : {1, 2, 4, 8, 16, 32, 32}) {
      const int64_t waited = until_next_attempt(chip);
      CHECK(waited >= days * kDay - 1 && waited < days * kDay + 3700);
    }
    CHECK_STR(chip.flash.running, "v1.0.0");

    // Another version waits only for the usual pause
    chip.offer = "v1.1.1";
    const int64_t waited = until_next_attempt(chip);
    CHECK(waited >= kDay - 1 && waited < kDay + 3700);
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 1);
    CHECK_STR(chip.flash.record.version, "v1.1.1");

    // A reset does not make the pause shorter
    chip.reset(false);
    chip.run();
    const int before = chip.update_hal.joins;
    chip.pass(kDay - 3600);
    CHECK_EQ(chip.update_hal.joins, before);
    chip.update_hal.join_error = chip.update_hal.install_error = nullptr;
    chip.update_hal.offered_image = "v1.1.1";
    until_next_attempt(chip);
    CHECK_STR(chip.flash.running, "v1.1.1");
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 0);
    // After one that worked it is a day as well
    chip.offer = chip.update_hal.offered_image = "v1.2.0";
    const int64_t after_success = until_next_attempt(chip);
    CHECK(after_success >= kDay - 1 && after_success < kDay + 3700);
    CHECK_STR(chip.flash.running, "v1.2.0");
  }

  // Of its own length
  Chip chip(std::string(kBase) + kOta + "pause = 7200\n");
  chip.offer = "v1.1.0";
  chip.update_hal.join_error = "no";
  chip.run();
  const int64_t waited = until_next_attempt(chip);
  CHECK(waited >= 7199 && waited < 7200 + 1900);

  // An attempt that cannot be counted does not start
  Chip broken;
  broken.offer = "v1.1.0";
  broken.update_hal.flash_broken = true;
  broken.run();
  broken.pass(kDay);
  CHECK_EQ(broken.update_hal.joins, 0);
  // The version it has already, and a record that makes no sense
  Chip same;
  same.forged = [&](const std::string& nonce) {
    return std::vector<std::pair<int64_t, std::string>>{{1000, update_to("v1.0.0", same.flash.key, kNodeId, nonce)}};
  };
  same.run();
  CHECK_EQ(same.update_hal.joins, 0);
  Chip garbage;
  memset(&garbage.flash.record, 0xff, sizeof garbage.flash.record);
  garbage.offer = "v1.1.0";
  garbage.run();
  CHECK_STR(garbage.flash.running, "v1.1.0");
}

void test_low_battery() {
  Chip chip;
  chip.offer = "v1.1.0";
  chip.room.millivolts[kBattery] = 1799;  // 3598 mV
  chip.run();
  CHECK_EQ(chip.update_hal.joins, 0);
  CHECK_EQ(chip.update_hal.saves, 0);  // it is no attempt, so a new battery helps at once
  chip.room.millivolts.clear();        // cannot be measured
  chip.next();
  CHECK_EQ(chip.update_hal.joins, 0);
  chip.room.millivolts[kBattery] = 1800;
  chip.next();
  CHECK_EQ(chip.update_hal.joins, 1);

  Chip any(std::string(kBase) + kOta + "min_battery = 0\n");
  any.offer = "v1.1.0";
  any.room.millivolts.clear();
  any.run();
  CHECK_EQ(any.update_hal.joins, 1);
  Chip higher(std::string(kBase) + kOta + "min_battery = 4001\n");
  higher.offer = "v1.1.0";
  higher.run();
  CHECK_EQ(higher.update_hal.joins, 0);
}

// The new image never gets an answer, for three reasons.
void test_rollback() {
  enum class Fault { kBridgeOff, kNoAnswer, kLosesKey };
  for (const Fault fault : {Fault::kBridgeOff, Fault::kNoAnswer, Fault::kLosesKey}) {
    Chip chip;
    chip.offer = "v1.1.0";
    chip.room.while_sending = [&] {
      const bool is_new = chip.flash.running == "v1.1.0";
      chip.room.bridge_on = !(is_new && fault == Fault::kBridgeOff);
      chip.answers = !(is_new && fault == Fault::kNoAnswer);
    };
    chip.update_hal.loses_key = fault == Fault::kLosesKey;
    chip.run();
    CHECK_EQ(chip.restarts, 1);
    CHECK_STR(chip.flash.running, "v1.1.0");
    CHECK(chip.state.update.on_trial && chip.flash.trial == Flash::Trial::kPending);
    const int64_t start = chip.room.clock_us;
    int wakes = 0;
    while (chip.flash.running == "v1.1.0" && wakes < 50) {
      CHECK_EQ(static_cast<int>(chip.state.update.trial_tries), wakes + 1);
      chip.next();
      ++wakes;
    }
    // The first attempt was right after the restart: 6 in all, after 1, 2, 4, 8 and 16 minutes
    CHECK_EQ(wakes, NodeUpdater::kTrialTries - 1);
    const int64_t minutes = (chip.room.clock_us - start) / kSecond / 60;
    CHECK_EQ(minutes, int64_t{31});
    CHECK_STR(chip.flash.running, "v1.0.0");
    CHECK(chip.flash.trial == Flash::Trial::kNone);
    CHECK_STR(chip.version_seen, "v1.0.0");  // the old one reports again at once
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 1);
    const int joins = chip.update_hal.joins;
    const int64_t waited = until_next_attempt(chip);
    CHECK_EQ(chip.update_hal.joins, joins + 1);
    CHECK(waited >= kDay - 1 && waited < kDay + 3700);
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 2);
  }

  // The bridge comes back in time
  Chip late;
  late.offer = "v1.1.0";
  late.room.while_sending = [&] { late.room.bridge_on = late.flash.running == "v1.0.0" || late.state.update.trial_tries >= 5; };
  late.run();
  for (int i = 0; i < 5; ++i) late.next();
  CHECK_STR(late.flash.running, "v1.1.0");
  CHECK(late.flash.trial == Flash::Trial::kNone && !late.state.update.on_trial);
  // and going away later is only a bridge that is away
  late.room.while_sending = nullptr;
  late.room.bridge_on = false;
  late.pass(2 * kDay);
  CHECK_STR(late.flash.running, "v1.1.0");

  // Sensor changes do not use up the attempts of the trial, nor the radio
  Chip busy;
  busy.offer = "v1.1.0";
  busy.room.while_sending = [&] { busy.room.bridge_on = busy.flash.running == "v1.0.0"; };
  busy.run();
  for (int i = 0; i < 20; ++i) {
    busy.room.change(1, kDoor, i % 2 == 0);
    busy.next();
  }
  CHECK_EQ(static_cast<int>(busy.state.update.trial_tries), 1);

  // Nothing to go back to: it goes on, and does not try to again at every failure
  Chip only;
  only.flash.trial = Flash::Trial::kPending;
  only.room.bridge_on = false;
  only.run();
  only.pass(kDay);
  CHECK(!only.state.update.on_trial);
  only.room.bridge_on = true;
  only.pass(3600);
  CHECK_STR(only.version_seen, "v1.0.0");

  // It cannot be confirmed: not kept
  Chip stuck;
  stuck.offer = "v1.1.0";
  stuck.update_hal.cannot_confirm = true;
  stuck.run();
  for (int i = 0; i < 5; ++i) stuck.next();
  CHECK_STR(stuck.flash.running, "v1.0.0");
}

// The new image crashes. The bootloader has gone back, and the crash costs a minute of silence and no radio.
void test_crash_on_trial() {
  Chip chip;
  chip.offer = "v1.1.0";
  chip.room.while_sending = [&] { chip.room.bridge_on = chip.flash.running == "v1.0.0"; };
  chip.run();
  CHECK_STR(chip.flash.running, "v1.1.0");
  chip.reset(true);
  CHECK_STR(chip.flash.running, "v1.0.0");
  CHECK_STR(chip.run(), "");
  CHECK_EQ(chip.room.radio_starts, 0);
  CHECK_EQ((chip.plan.wake_at_us - chip.room.clock_us) / kSecond, int64_t{60});
  chip.next();
  CHECK_EQ(chip.update_hal.joins, 1);
  const int64_t waited = until_next_attempt(chip);
  CHECK(waited >= kDay - 100 && waited < kDay + 3700);
}

// The power goes at each step of an update, one after the other, and the node has to end up with an image that works.
void test_power_cuts() {
  int with_new_image = 0;
  int cuts = 0;
  for (int cut = 0; cut < 20; ++cut) {
    Chip chip;
    chip.offer = "v1.1.0";
    chip.update_hal.cut_after = cut;
    chip.run();
    if (chip.update_hal.cut_after >= 0) break;  // there were fewer steps
    ++cuts;
    // Not on trial any more after the restart that a power cut is, and no second attempt on the same day
    CHECK(chip.flash.trial == Flash::Trial::kNone);
    CHECK(chip.update_hal.joins <= 1);
    if (chip.flash.running == "v1.1.0") ++with_new_image;
    const std::string after = chip.flash.running;
    chip.pass(kDay / 2);
    CHECK_STR(chip.flash.running, after);
    CHECK(chip.update_hal.joins <= 1);
    CHECK_STR(chip.version_seen, after);
    // and after two days everyone has the new one, without a failure on the record
    chip.pass(2 * kDay);
    CHECK_STR(chip.flash.running, "v1.1.0");
    // The next version is not held up by it
    chip.offer = chip.update_hal.offered_image = "v1.2.0";
    chip.pass(2 * kDay);
    CHECK_STR(chip.flash.running, "v1.2.0");
    CHECK_EQ(static_cast<int>(chip.flash.record.attempts), 0);
  }
  // The record of an update that worked, left there by a power cut, holds nothing up
  Chip left_over;
  left_over.flash.running = "v1.1.0";
  left_over.flash.record = {UpdateRecord::kFormat, 1, "v1.1.0"};
  left_over.offer = left_over.update_hal.offered_image = "v1.2.0";
  left_over.run();
  CHECK_STR(left_over.flash.running, "v1.2.0");

  // Before and after the record, in the join, in the download, after the change of slot, before and after confirming, and
  // before and after the record is cleared
  CHECK_EQ(cuts, 9);
  CHECK(with_new_image >= 3 && with_new_image < cuts);
}

// An image without a configuration of its own takes the stored one.
void test_which_configuration() {
  BoardProfile board;
  CHECK_EQ(board.parse(kBoardText, strlen(kBoardText), nullptr), LANOT_OK);
  std::string example = kBase;
  example.replace(example.find("02:00"), 17, "00:00:00:00:00:00");
  std::string stored = kBase;
  stored.replace(stored.find("office"), 6, "attic");
  const auto choose = [&](const char* first, const char* second, std::string* room, BatteryConfigError (&errors)[2]) {
    DeviceConfig device;
    BatteryConfig config;
    const char* texts[] = {first, second};
    const int used = load_first_config(texts, 2, board, kEsp32C6Pins, &device, &config, errors);
    *room = used >= 0 ? config.room : "";
    return used;
  };
  std::string room;
  BatteryConfigError errors[2];
  CHECK_EQ(choose(kBase, stored.c_str(), &room, errors), 0);
  CHECK_STR(room, "office");
  CHECK_EQ(choose(example.c_str(), stored.c_str(), &room, errors), 1);
  CHECK_STR(room, "attic");
  CHECK_EQ(choose(example.c_str(), "", &room, errors), -1);
  CHECK(strstr(errors[0].message, "placeholder") != nullptr);
  CHECK_STR(errors[1].message, "");
  CHECK_EQ(choose(example.c_str(), "room = a\nnonsense\n", &room, errors), -1);
  CHECK(strncmp(errors[1].message, "line 2: ", 8) == 0);
  CHECK_EQ(choose(nullptr, kBase, &room, errors), 1);
}

std::string problem(const std::string& text) {
  DeviceConfig device;
  BoardProfile board;
  CHECK_EQ(device.parse(text.data(), text.size(), nullptr), LANOT_OK);
  CHECK_EQ(board.parse(kBoardText, strlen(kBoardText), nullptr), LANOT_OK);
  BatteryConfig config;
  BatteryConfigError error;
  load_battery_config(device, board, kEsp32C6Pins, &config, &error);
  return error.message;
}

void test_config() {
  const std::string base = kBase;
  const std::string good = base + kOta;
  CHECK_STR(problem(good), "");
  CHECK_STR(problem(good + "listen = 1000\npause = 60\nmin_battery = 0\n"), "");
  CHECK_STR(problem(base + "[Ota ota]\n"), "ota: url is not set");
  CHECK_STR(problem(base + "[Ota ota]\nurl = http://example.com/a\n"), "ota: url has to start with https://");
  CHECK_STR(problem(good + "listen = 2000\n"), "ota: listen has to be a number from 5 to 1000");
  CHECK_STR(problem(good + "pause = 59\n"), "ota: pause has to be a number from 60 to 2592000");
  CHECK_STR(problem(good + "min_battery = low\n"), "ota: min_battery has to be a number from 0 to 100000");
  CHECK_STR(problem(good + "allow_unsigned_images = maybe\n"), "ota: allow_unsigned_images is not true or false");
  CHECK_STR(problem(good + "[Ota more]\nurl = https://example.com/b\n"), "there is more than one [Ota]");
  const std::string without = base.substr(0, base.find("[Battery"));
  CHECK_STR(problem(without + kOta), "[Ota] needs a [Battery], or min_battery = 0 to update whatever the battery has");
  CHECK_STR(problem(without + kOta + "min_battery = 0\n"), "");
  CHECK_STR(problem(base + "[Contact firmware]\npin = gpio3\n"),
            "the name firmware is taken, the node reports its version with it");
}

}  // namespace

int main() {
  test_format();
  test_no_answer();
  test_nothing_waits();
  test_update_and_confirm();
  test_forged();
  test_attempt_limit();
  test_low_battery();
  test_rollback();
  test_crash_on_trial();
  test_power_cuts();
  test_which_configuration();
  test_config();
  return check::report();
}
