# 8 MiB flash variant — ESP32-C6

The unused FFat partition was removed; the crash dump was relocated to 0x7F0000. Both OTA slots, NVS and the legacy migration area retain their original offsets and sizes. 128 KiB (0x7D0000 - 0x7EFFFF) is unallocated. Firmware 3.1.0 is 1,596,192 bytes, which leaves 2,335,968 bytes per OTA slot.

Build from the project root with the same Arduino ESP32 core as the original:

```sh
arduino-cli compile --fqbn 'esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=custom' smart_home_controller
```

First installation of the new partition table requires USB, not OTA. Back up existing settings before flashing; do not erase provisioned devices without a recovery plan. Test on an unprovisioned board first, with mains disconnected. Verify the actual flash capacity, boot, Wi-Fi, MQTT, RF, local controls, OTA in both directions and crash dump support. The original hardware checklist remains applicable. The RF test sketch documentation still describes the original 16 MB development board.

Static partition alignment, bounds and overlap checks passed. Firmware 3.1.0 compiles for ESP32-C6 with core 4.0.0; tests on physical hardware remain outstanding. This is not an ESP32-S3 port or a production safety approval.
