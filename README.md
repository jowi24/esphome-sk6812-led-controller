# ESPHome for the SK6812 LED Controller

ESPHome configuration, custom components and test tools for the
[SK6812 LED Controller](https://github.com/jowi24/sk6812-led-controller), an open-hardware
ESP32-C3 board with USB-C Power Delivery for 5 V SK6812 RGBW strips. The board was built
for a TV ambilight driven by [diyHue](https://github.com/diyhue/diyHue) (Philips Ambilight + Hue).

This repository answers one question: **can ESPHome replace the Arduino diyHue firmware on a
single-core ESP32-C3 without flickering?** Short answer: yes, but not with the RMT driver.
With the [`diyhue_native_multi`](#diyhue_native_multi) component, an ESPHome node is a full
diyHue light: discovery, control and Entertainment, plus Home Assistant on top.

## Key finding: RMT flickers on the ESP32-C3, DMA does not

The ESP32-C3 has one core and no RMT DMA. The RMT driver refills its small buffer from an
interrupt. During a diyHue Entertainment stream (25 frames/s over Wi-Fi), Wi-Fi interrupts
delay the refill and the LEDs receive corrupted bits. Outputs that send the whole frame by
DMA are immune.

| LED output | Result under Entertainment + Wi-Fi load |
|---|---|
| `esp32_rmt_led_strip`, `rmt_symbols: 48` (like NeoPixelBus) | heavy flicker, board drops off Wi-Fi for ~15 s |
| `esp32_rmt_led_strip`, `rmt_symbols: 96` (ESPHome default on C3) | slight flicker |
| `esp32_spi_led_strip` (this repo, SPI2 + DMA) | no flicker, also in a 10 min run |
| `i2s_clockless_led_strip` (ESPHome ≥ 2026.11, I2S + DMA) | no flicker, also in a 10 min run |

Details, method and numbers: [docs/flicker-test.md](docs/flicker-test.md).

**Recommendation:** use `i2s_clockless_led_strip` on ESPHome 2026.11 or newer. It is part of
ESPHome, so you need no external component. Use `esp32_spi_led_strip` from this repository
on older ESPHome versions, or if the I2S peripheral is already taken.

## Contents

| Path | What |
|---|---|
| [examples/diyhue-native-multi.yaml](examples/diyhue-native-multi.yaml) | Full diyHue light: one strip as three lights (25/30/25 LEDs), discovered and controlled by diyHue, Entertainment, Home Assistant |
| [examples/diyhue-entertainment-poc.yaml](examples/diyhue-entertainment-poc.yaml) | Earlier proof of concept: Entertainment stream only (UDP 2100), no diyHue HTTP API |
| [examples/bed-light-15v.yaml](examples/bed-light-15v.yaml) | Bed light with 180 LEDs, without diyHue or custom components: requests 15 V, stays dark with an unsuitable charger, survives chargers that cut power on an early request |
| [components/diyhue_native_multi](components/diyhue_native_multi) | diyHue `native_multi` protocol: `/detect`, `/state`, `/config` and the Entertainment stream |
| [components/husb238_pd](components/husb238_pd) | USB-PD voltage selection with the HUSB238 (select entity, stored across reboots) |
| [components/esp32_spi_led_strip](components/esp32_spi_led_strip) | Addressable light platform for SK6812/WS2812 via SPI + DMA |
| [tools/udp_test.py](tools/udp_test.py) | Sends diyHue Entertainment frames, optionally with extra Wi-Fi load |
| [tools/testbilder](tools/testbilder) | Full-screen test images (1920×1080 PNG) for calibrating the strip's colors against the wall |
| [docs/migrating-from-arduino.md](docs/migrating-from-arduino.md) | Moving a board from diyHue's Arduino firmware to ESPHome over Wi-Fi, without a new TV setup |
| [docs/flicker-test.md](docs/flicker-test.md) | Test method and results |

## Test images for color calibration

[tools/testbilder](tools/testbilder) holds plain full-screen images to play on the TV (Kodi, USB stick,
any media player) while you set the calibration numbers of the example (gain, mix, blend) live in Home
Assistant. Compare the strip with the wall behind the TV by eye, with the TV's ambilight switched on:

| File | Shows | Use |
|---|---|---|
| `01_streifen_rgb.png` | left red, middle green, right blue | segments assigned correctly; blend between segments |
| `02_weiss.png` | white (255/255/255) | white balance (gain): the strip should look as neutral as the wall |
| `03_grau50.png` | 50 % gray (128/128/128) | control for the white balance; gray must look just as neutral |
| `04_rot.png`, `05_gruen.png`, `06_blau.png` | pure red, green, blue | primaries (mix): compare the hue of strip and wall |
| `07_verlauf_rot_blau.png` | gradient red → blue | too purple or too pink in the transition |

Film the comparison with a fixed camera white balance, otherwise the camera evens out the very
difference you are looking at.

## esp32_spi_led_strip

```yaml
external_components:
  - source: github://jowi24/esphome-sk6812-led-controller
    components: [esp32_spi_led_strip]

light:
  - platform: esp32_spi_led_strip
    name: "LED strip"
    pin: GPIO10
    num_leds: 80
    channel_colors: GRBW
    # max_refresh_rate: 16ms   # optional
```

- Tested with ESPHome 2026.10.2 and 2026.11.0 on the ESP32-C3 (ESP-IDF framework). ESPHome 2026.11 changed the addressable light internals; the component supports both.
- Uses SPI2 (`SPI2_HOST`) with DMA. Only one instance, and the SPI2 bus is not available to other devices.
- 3.2 MHz SPI clock, 4 SPI bits per LED bit: `0` → `1000` (0.31 µs high), `1` → `1100` (0.63 µs high). Fits SK6812 and WS2812.
- 100 µs low before and after each frame (reset).
- A new frame does not block while the previous one is still being sent; it is sent in the next loop.
- Needs 4 bytes of DMA memory per LED byte (80 RGBW LEDs: ~1.3 KB).

## diyhue_native_multi

Speaks the protocol of diyHue's Arduino strip firmwares (`Generic_SK6812_Strip`,
`Generic_WS2812_Strip`), so the bridge treats the ESPHome node like its own firmware.
Each diyHue light is an addressable light, usually a `partition` of one strip.
Full configuration: [examples/diyhue-native-multi.yaml](examples/diyhue-native-multi.yaml).

```yaml
external_components:
  - source: github://jowi24/esphome-sk6812-led-controller
    components: [diyhue_native_multi]

web_server:        # diyHue talks HTTP on port 80
  port: 80

udp:
  id: diyhue_udp
  port: 2100

diyhue_native_multi:
  udp_id: diyhue_udp
  name: Hue SK6812 strip TV        # name in diyHue, max. 32 characters
  lights: [light_1, light_2, light_3]
  # model_id: LST002
  # light_type: sk6812_strip
  # entertainment_timeout: 1500ms
```

| Interface | Behavior |
|---|---|
| `GET /detect` | name, number of lights, `protocol: native_multi`, model ID, type, MAC, version |
| `GET /state?light=N` | `on`, `bri`, `xy`, `ct`, `hue`, `sat`, `colormode` of light N (from 1) |
| `PUT /state` | `{"N": {...}}` per light: `on`, `bri`, `bri_inc`, `xy`, `ct`, `hue`, `sat`, `transitiontime`, `alert` |
| `GET /config` | segment sizes and IP, read-only |
| UDP 2100 | Entertainment: 4 bytes per light (number from 0, R, G, B), written raw to the LEDs |

- `web_server_idf` routes only GET, POST and OPTIONS, so the component registers its own
  `PUT /state` handler on the ESP-IDF HTTP server. That is why it needs C++ and cannot be
  done in YAML. The light calls run in the main loop (`defer()`), not in the HTTP task.
- Colors: `xy` and `hue/sat` become linear RGB (white channel off), `ct` becomes the
  white channel plus an RGB tint (like the Arduino firmware). Brightness 1–254 maps to 0–100 %.
- `GET /state` reports the Hue values diyHue last set. If the light was changed elsewhere
  (Home Assistant, web UI), it reports `xy` computed from the current RGB instead.
- While Entertainment frames arrive, the stream owns the LEDs: commands still update the
  lights' state but do not draw. After `entertainment_timeout` without frames, every light
  shows its own state again.
- Entertainment calibration at runtime (see the `number:` block in the example):
  `set_stream_gain(channel, factor)` scales red/green/blue of the white part of each stream color
  (min of R, G, B; factor 0–2), e.g. to warm up the bluish white a Philips TV sends. Pure colors
  stay untouched; plain channel factors would turn the TV's blue (40/0/236) violet
  (TV board: R 1.0 / G 0.78 / B 0.44).
  `set_stream_mix(to, from, factor)` adds factor × the color part (above the white part) of one
  channel to another. It adapts the SK6812 primaries to the TV's own LEDs, whose red is more
  orange and green more yellow (TV board: red→green 0.06, green→red 0.40, blue→red −0.17,
  red→blue −0.10). Grays are not affected, so white balance and mix can be tuned separately.
  `set_blend_leds(n)` fades n LEDs between neighbouring lights instead of hard edges; lights
  must be listed in physical order. Both only affect the stream, not normal light commands.
- Not supported: settings via `POST /` (Arduino web UI), hardware buttons, static IP. Use
  ESPHome options instead.
- Replacing an Arduino board on the same ESP keeps the MAC, so diyHue keeps its light IDs.
  How the TV board was moved over Wi-Fi: [docs/migrating-from-arduino.md](docs/migrating-from-arduino.md).

## husb238_pd

USB-PD voltage selection with the Hynetek HUSB238. The chip negotiates a contract on its own
(set by its VSET resistor); this component reads the contract and the source's offers over I2C
and requests another fixed voltage. ESPHome's own `husb238` component only reports attach and
CC direction.

```yaml
external_components:
  - source: github://jowi24/esphome-sk6812-led-controller
    components: [husb238_pd]

i2c:
  sda: GPIO1
  scl: GPIO0

husb238_pd:
  # address: 0x08
  # update_interval: 2s
  voltage:                 # select: 5 / 9 / 12 / 15 / 18 / 20 V
    name: "USB-PD voltage"
  contract_voltage:
    name: "USB-PD contract voltage"
  contract_current:
    name: "USB-PD contract current"
  contract_power:
    name: "USB-PD power"
  status:                  # e.g. "PD 20 V / 3.00 A", "no PD, Type-C 5 V / 3.0 A", plus the last error
    name: "USB-PD status"
  source_capabilities:     # e.g. "5 V 3 A, 9 V 3 A, 15 V 3 A, 20 V 3 A"
    name: "USB-PD source offers"
```

- Selecting a voltage requests it and waits up to 3 s until the HUSB238 reports the new
  contract (three reads in a row). A voltage the source does not offer, or a source without
  PD, is rejected; the status shows why and the select returns to the actual voltage.
- The chosen voltage is stored in flash. After a power cycle the HUSB238 starts with its VSET
  voltage again, and the component requests the stored one as soon as a contract is there.
- If the board resets during a switch (for example because the supply collapses), the next boot
  does not request that voltage again automatically. Select it again to retry.
- The LEDs keep running during a switch; the board's buck converter takes 5–20 V.
- VBUS itself is measured with ESPHome's `adc` sensor (GPIO3, 100k/10k divider, factor 11),
  see [examples/diyhue-native-multi.yaml](examples/diyhue-native-multi.yaml).
- Tested: 9 ↔ 12 ↔ 15 ↔ 20 V in 181 ms each, VBUS follows within 0.1 V; 18 V (not offered by
  the source) rejected; stored 12 V requested again after unplugging the supply.

## Status

- [x] Flicker-free LED output on the ESP32-C3 under Entertainment load
- [x] Entertainment stream with three segments, timeout, MOSFET power switching
- [x] diyHue protocol (`/detect`, `/state` of native_multi) with `diyhue_native_multi`
- [x] Tested end to end with a diyHue bridge and a TV (Philips Ambilight+Hue): discovery, setup, Entertainment without flicker
- [x] In daily use on the TV, moved from the Arduino firmware over Wi-Fi without a new TV setup
- [x] USB-PD voltage selection (HUSB238) and VBUS measurement
- [ ] LED current budget from the PD contract (ESPHome's `power_estimation` limiter does not fit raw Entertainment frames yet)

Hardware: GPIO10 LED data (via 74AHCT1G125 level shifter), GPIO4 strip MOSFET, GPIO7 status LED.
Full pinout in the [hardware repository](https://github.com/jowi24/sk6812-led-controller).

## License

MIT, see [LICENSE](LICENSE).
