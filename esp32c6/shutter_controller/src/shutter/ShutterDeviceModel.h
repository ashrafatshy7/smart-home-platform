#pragma once
// The dual-shutter product as a DeviceModel: two Cover channels backed by
// ShutterController (the single place that drives the relays).

#include "../device/DeviceModel.h"
#include "ShutterController.h"

namespace sc {

class ShutterDeviceModel : public DeviceModel {
 public:
  explicit ShutterDeviceModel(ShutterController& c) : c_(c) {}

  const char* deviceType() const override;
  uint8_t channelCount() const override { return ShutterController::count(); }
  bool channel(uint8_t index, ChannelState& out) const override;

 private:
  ShutterController& c_;
};

}  // namespace sc
