#include "DeviceModel.h"

namespace sc {

const char* toString(Capability c) {
  switch (c) {
    case Capability::Cover: return "cover";
    case Capability::OnOff: return "onoff";
  }
  return "?";
}

}  // namespace sc
