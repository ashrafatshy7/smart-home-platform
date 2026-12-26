#pragma once
// Shared vocabulary types used by every module.

#include <stdint.h>

namespace sc {

// The controller drives exactly two shutters, each with two relays.
constexpr uint8_t kShutterCount = 2;
constexpr uint8_t kAllShutters = 0xFF;
constexpr int8_t kNoPin = -1;
constexpr int16_t kNoCode = -1;  // "no RF command byte configured"

enum class Direction : int8_t { Down = -1, None = 0, Up = 1 };

// What a motor driver is asked to do.
enum class MotorCommand : uint8_t { Stop, Up, Down };

// What a user (or Home Assistant) asks a shutter to do.
enum class ShutterAction : uint8_t { Open, Close, Stop, SetPosition };

enum class CommandSource : uint8_t { Internal, Mqtt, Web, Button, Remote, Serial, App, Cloud };

const char* toString(CommandSource s);
const char* toString(ShutterAction a);
const char* toString(MotorCommand c);
// Accepts open/up, close/down, stop (case-insensitive).
bool parseAction(const char* s, ShutterAction& out);
// Accepts up, stop, down (case-insensitive).
bool parseMotorCommand(const char* s, MotorCommand& out);
// A whole text that is a decimal number 0..100. Not "50x", "nan", "0x10" or "".
bool parsePercent(const char* s, float& out);

inline Direction directionOf(MotorCommand c) {
  return c == MotorCommand::Up ? Direction::Up : c == MotorCommand::Down ? Direction::Down : Direction::None;
}

inline MotorCommand motorCommandOf(ShutterAction a) {
  return a == ShutterAction::Open ? MotorCommand::Up : a == ShutterAction::Close ? MotorCommand::Down : MotorCommand::Stop;
}

inline ShutterAction actionOf(MotorCommand c) {
  return c == MotorCommand::Up ? ShutterAction::Open : c == MotorCommand::Down ? ShutterAction::Close : ShutterAction::Stop;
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
