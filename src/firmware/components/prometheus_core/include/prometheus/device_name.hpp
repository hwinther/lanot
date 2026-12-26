// The name that the owner gives to one device, such as "Stue, vinduet". Without one it goes by the class name of its root
// node, which all devices with the same firmware share. That one stays in `uname`, where clients compare it.
#pragma once

#include <cstddef>

#include "prometheus/reply.hpp"

namespace prometheus {

// In bytes of UTF-8, so 48 letters from a to z, or 24 of æ, ø and å.
constexpr size_t kMaxDeviceName = 48;

// nullptr when `text` can be a name, or what is wrong with it. A name is UTF-8 without spaces at the ends, and without
// characters that nobody sees or that change how the text around them is shown.
const char* device_name_problem(const char* text);

// Keeps the name while the power is off. A save is complete or has not happened, as with AuthStore.
class NameStore {
 public:
  // Empty when there is none, or when it cannot be read.
  virtual void load(char (&name)[kMaxDeviceName + 1]) = 0;
  // An empty name removes it.
  virtual bool save(const char* name) = 0;

 protected:
  ~NameStore() = default;
};

// Call it with the platform lock held, except begin(), which comes before the servers and the console start.
class DeviceName {
 public:
  // Gets the new name, empty when it was removed, with the platform lock held.
  using OnChange = void (*)(const char* name);

  // Without begin() there is no name, and none can be set.
  void begin(NameStore& store, OnChange on_change = nullptr);

  // Empty when there is none.
  const char* get() const { return name_; }

  // `name` answers the name, or None. `name <text>`, or name?value=, sets it and answers `ok` or what is wrong with it.
  // Empty and `none` remove it, so no device can be called "None".
  void command(const char* argument, Reply& reply);

 private:
  NameStore* store_ = nullptr;
  OnChange on_change_ = nullptr;
  char name_[kMaxDeviceName + 1] = "";
};

}  // namespace prometheus
