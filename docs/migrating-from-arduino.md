# Moving a board from diyHue's Arduino firmware to ESPHome

How the TV board (ESP32-C3, SK6812 LED Controller v0.5) went from a port of diyHue's
`Generic_SK6812_Strip` Arduino firmware to ESPHome with
[`diyhue_native_multi`](../components/diyhue_native_multi) and
[`husb238_pd`](../components/husb238_pd), without touching the TV or the diyHue setup.

## Why the TV does not notice

diyHue identifies a `native_multi` light by **MAC address, light number and model ID**.
The ESPHome node reports the same values in `GET /detect` (same chip, so the same MAC;
same number of lights; model ID `LST002`). diyHue keeps its light IDs, and the
Ambilight+Hue setup on the TV, which refers to those IDs, keeps working.

Keep the same:

- the ESP (MAC),
- the number of lights and their order (light 1 = first segment of the strip),
- the IP address (diyHue stores it; a DHCP reservation by MAC does this for you),
- the name in diyHue (`name:` of `diyhue_native_multi`), if you want it to look the same.

The bridge must have the IP **without** a trailing slash (`192.168.1.50`, not
`192.168.1.50/`). HTTP still works with the slash, but the Entertainment stream (UDP)
fails with "Name or service not known".

## Flashing over Wi-Fi

The Arduino firmware has an update page (`HTTPUpdateServer`, `POST /update`, form field
`firmware`). It accepts ESPHome's `firmware.ota.bin`:

```sh
curl -F "firmware=@firmware.ota.bin" http://<ip>/update
```

This only works because the image fits into the Arduino partition table and the old
bootloader can start it:

| | Arduino (arduino-esp32 2.0.17) | ESPHome 2026.11 (ESP-IDF) |
|---|---|---|
| Bootloader | ESP-IDF 4.4 | ESP-IDF 5.5 |
| App slots | 2 × 1.25 MB (`0x140000`) | 2 × 1.75 MB (`0x1C0000`) |
| NVS | 20 KB | 448 KB |

- The ESPHome image of [examples/diyhue-native-multi.yaml](../examples/diyhue-native-multi.yaml)
  is about 1.04 MB, so it fits into a 1.25 MB slot. Check the size before you flash.
- The IDF 4.4 bootloader starts the IDF 5.5 app. Later ESPHome OTA updates (web server or
  `esphome upload`) also work; they write to the other 1.25 MB slot.
- ESPHome logs `Bootloader too old for OTA rollback`. If an update does not boot, the board
  does **not** fall back to the previous image; you need USB then. Flashing the ESPHome
  factory image once over USB replaces bootloader and partition table and removes both
  limits.
- Settings of the Arduino firmware (light states, PD voltage) are not taken over. With
  `restore_mode: ALWAYS_OFF` the lights start off, like `startup: 2` in the Arduino firmware.

Safer path, if the board is reachable by USB: read the whole flash first
(`esptool read-flash 0 0x400000 backup.bin`), then flash ESPHome's factory image.

## Results on the TV

- No new setup on the TV; Ambilight started on the first try.
- Entertainment: 15–24 frames/s (the TV and bridge set the rate), no invalid packets,
  no flicker with `i2s_clockless_led_strip`.
- 13 min stream on the test board: 19,479 frames, free heap stable at about 190 KB.
- USB-PD: the charger at the TV offers 5 V/3 A, 9 V/2 A and 12 V/1.5 A; the HUSB238
  negotiates 9 V/2 A on its own.
