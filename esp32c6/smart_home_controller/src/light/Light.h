#pragma once
// A light: one relay and, when there is one, a push button on the wall. One line in
// smart_home_controller.ino makes one:
//
//   Light light1(3, Relay{3}, Button{6});   // relay; push button to GND
//   Light light2(4, Relay{7});              // without a button
//
// Its name is a setting: the user chooses it in the app.
//
//  * The button toggles the light when it is pressed, also without Wi-Fi.
//  * The light is off after every start: after a power cut nothing goes on by itself.
//  * With unknown wiring the relay pin is not touched at all (as for a shutter).

#include <Arduino.h>

#include "../config/Config.h"
#include "../device/Device.h"
#include "../input/Debouncer.h"

namespace sc {

class Light : public Device {
 public:
  Light(uint8_t number, Relay relay, Button button = Button{kNoPin})
      : Device(number), codeRelay_(relay), codeButton_(button) {}

  // The light with the number index + 1, or nullptr.
  static Light* at(int index);

  Capability capability() const override { return Capability::OnOff; }
  void addDefaults(AppConfig& cfg) const override;
  bool begin(const Context& ctx) override;
  void loop(uint32_t nowMs) override;
  void state(ChannelState& out) const override;
  bool command(DeviceAction action, float position, CommandSource source) override;
  // Stays as it is, but takes no new command.
  void halt(const char*) override { halted_ = true; }
  void release() override { halted_ = false; }
  void eraseSaved() override {}  // it stores nothing

  bool on() const { return on_; }
  const LightConfig& config() const { return cfg_->lights[index()]; }  // the settings, see hw_

 private:
  bool buttonPressed() const { return digitalRead(hw_.buttonPin) == LOW; }
  void write(bool on);

  const Relay codeRelay_;
  const Button codeButton_;
  const AppConfig* cfg_ = nullptr;
  // The pins and the polarity it was started with. New ones in the settings count from the
  // restart on: until then, a new relay pin can still be the relay of a motor.
  LightConfig hw_{};
  Debouncer button_;
  bool relayOk_ = false;
  bool halted_ = false;
  bool on_ = false;
  uint32_t revision_ = 0;
  CommandSource lastSource_ = CommandSource::Internal;
};

}  // namespace sc
