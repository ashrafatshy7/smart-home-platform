#pragma once
// Everything that is connected to the board is a Device: shutters and lights, later
// other things (a socket...). The sketch only constructs them:
//
//   Shutter shutter1(1, Relays{0, 1}, Buttons{18, 19, 20});
//   Light light1(3, Relay{3}, Button{6});
//
// The constructor puts the object on a list, and the application works with that
// list: it starts every device, runs it, passes commands on and reports its state,
// without knowing what it is. A new kind of device is a new class that inherits from
// this one; its actions are added to DeviceAction (core/Types.h).
//
// The list has the order of the lines in the sketch, and that is the order in which the
// devices are shown everywhere: app, server, Home Assistant, serial console. Nothing on
// the way may sort them.
//
// The number is the device's identity: the saved position and settings, the app, the
// server and Home Assistant all go by it. It must stay the same when lines are added,
// moved or removed. It says nothing about the order.
//
// The constructors run before setup(): they only remember what they were given. The
// pins are used from begin() on.

#include <stdint.h>

#include "../core/Types.h"
#include "Channel.h"

namespace sc {

struct AppConfig;
class ConfigStore;

class Device {
 public:
  struct Context {
    AppConfig* cfg;
    ConfigStore* store;
  };

  explicit Device(uint8_t number);  // 1..kMaxDevices, each number once
  virtual ~Device();
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;

  uint8_t number() const { return number_; }     // "ch" in the app, N in the topic shutterN or lightN
  uint8_t index() const { return static_cast<uint8_t>(number_ - 1); }

  virtual Capability capability() const = 0;
  // Puts its factory settings, with the pins from the constructor, into cfg.
  virtual void addDefaults(AppConfig& cfg) const = 0;
  // Starts the hardware. False when something is wrong with it.
  virtual bool begin(const Context& ctx) = 0;
  virtual void loop(uint32_t nowMs) = 0;
  virtual void state(ChannelState& out) const = 0;
  // From any source: the app, the cloud, a button... False when it was refused.
  virtual bool command(DeviceAction action, float position, CommandSource source) = 0;
  // Before a restart or a firmware upload: a safe state, and no new command until release().
  virtual void halt(const char* why) = 0;
  virtual void release() = 0;
  // Factory reset: what it stored itself (not the settings).
  virtual void eraseSaved() = 0;

  // ---- the list, in the order of the lines in the sketch
  static Device* first() { return first_; }
  Device* next() const { return next_; }
  static Device* find(int number);  // nullptr: there is none
  // The device that an MQTT topic is about: "shutter2/set" or "light3/set", without the
  // base. `rest` gets what follows the '/'. nullptr: there is none of that kind and number.
  static Device* ofTopic(const char* topic, const char*& rest);
  // The highest number in use. The server takes it as the number of channels.
  static uint8_t highestNumber();

  static bool beginAll(const Context& ctx);  // false when one of them could not be started
  static void loopAll(uint32_t nowMs);
  static void haltAll(const char* why);
  static void releaseAll();
  static void eraseAllSaved();

 protected:
  // Takes it off the list: a device that cannot be used.
  void leave();

 private:
  static Device* first_;
  static Device* refused_;  // a number that is not 1..kMaxDevices, or used twice
  Device* next_ = nullptr;
  uint8_t number_;
};

}  // namespace sc
