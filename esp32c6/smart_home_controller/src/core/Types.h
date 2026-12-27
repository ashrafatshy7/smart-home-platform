#pragma once
// Shared vocabulary types used by every module.

#include <stdint.h>

#include "../../Features.h"

namespace sc {

// Devices of one board (see device/Device.h): as many as the ESP32-C6 has usable GPIOs, so
// the pins run out first. The server, the app and Home Assistant take numbers up to 32.
constexpr uint8_t kMaxDevices = 22;
// A set of devices: bit 0 is the device with the number 1.
using DeviceMask = uint32_t;
static_assert(kMaxDevices <= 8 * sizeof(DeviceMask), "a bit for every device");
constexpr uint8_t kAllShutters = 0xFF;
constexpr int8_t kNoPin = -1;
constexpr int16_t kNoCode = -1;  // "no RF command byte configured"

enum class Direction : int8_t { Down = -1, None = 0, Up = 1 };

// What a motor driver is asked to do.
enum class MotorCommand : uint8_t { Stop, Up, Down };

// What a user (or Home Assistant) asks a device to do. A device refuses what is not for
// its kind: a shutter On and Off, a light everything else.
enum class DeviceAction : uint8_t { Open, Close, Stop, SetPosition, On, Off };
inline bool isSwitchAction(DeviceAction a) { return a == DeviceAction::On || a == DeviceAction::Off; }

enum class CommandSource : uint8_t { Internal, Mqtt, Web, Button, Remote, Serial, App, Cloud };

const char* toString(CommandSource s);
const char* toString(DeviceAction a);
const char* toString(MotorCommand c);
// Accepts open/up, close/down, stop, on, off (case-insensitive).
bool parseAction(const char* s, DeviceAction& out);
// Accepts up, stop, down (case-insensitive).
bool parseMotorCommand(const char* s, MotorCommand& out);
// A whole text that is a decimal number 0..100. Not "50x", "nan", "0x10" or "".
bool parsePercent(const char* s, float& out);

inline Direction directionOf(MotorCommand c) {
  return c == MotorCommand::Up ? Direction::Up : c == MotorCommand::Down ? Direction::Down : Direction::None;
}

inline MotorCommand motorCommandOf(DeviceAction a) {
  return a == DeviceAction::Open ? MotorCommand::Up : a == DeviceAction::Close ? MotorCommand::Down : MotorCommand::Stop;
}

inline DeviceAction actionOf(MotorCommand c) {
  return c == MotorCommand::Up ? DeviceAction::Open : c == MotorCommand::Down ? DeviceAction::Close : DeviceAction::Stop;
}

// Wrap-safe "a is at or after b" for millis() timestamps.
inline bool timeReached(uint32_t now, uint32_t at) { return static_cast<int32_t>(now - at) >= 0; }

// Wrap-safe time since `since`, 0 when `since` is later than `now`. The main loop
// reads millis() once per pass, but a command in that pass may stamp a later
// millis(): a plain `now - since` would then be about 4 billion.
// "Later" is at most a minute; everything else counts up to 49.7 days (a signed
// difference returned 0 from day 25 on, and relays waited for weeks).
inline uint32_t elapsedMs(uint32_t now, uint32_t since) {
  constexpr uint32_t kMaxLeadMs = 60000;
  const uint32_t d = now - since;
  return d > UINT32_MAX - kMaxLeadMs ? 0 : d;
}

}  // namespace sc
