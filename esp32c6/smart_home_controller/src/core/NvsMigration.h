#pragma once
// Moves the data of firmware 2.x into the larger NVS partition of 3.x.
//
// Firmware 3.x uses its own partition table (partitions.csv) with a 256 KB "nvs"
// partition elsewhere in flash. The old 20 KB area at 0x9000 is kept as
// "nvs_legacy" (subtype "undefined", so the Arduino core never formats it by
// mistake).
//
// On the first start after the USB update, every entry of nvs_legacy (device
// identity and setup code, settings including the Wi-Fi network, positions,
// paired apps) is copied into the new partition, checked, marked as done, and
// the legacy area is erased (it held secrets). Later starts only read the
// marker. Nothing happens on a new device (the legacy area is empty).

namespace sc {

class NvsMigration {
 public:
  // Call first in setup(), before anything opens Preferences.
  static void run();
};

}  // namespace sc
