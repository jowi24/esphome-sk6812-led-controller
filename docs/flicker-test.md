# Flicker test: LED outputs on the ESP32-C3 under diyHue Entertainment load

Date: 2026-11-20. Board: SK6812 LED Controller v0.5 (ESP32-C3-WROOM-02), strip of more than
200 SK6812 RGBW LEDs, of which 80 are driven (like the TV ambilight). Power from a USB-PD charger.
Firmware: [examples/diyhue-entertainment-poc.yaml](../examples/diyhue-entertainment-poc.yaml),
only the light platform changed between runs.

## Background

The original problem showed up with the Arduino diyHue firmware: the strip flickered during
Philips Ambilight + Hue, although the bridge sent clean, constant frames. NeoPixelBus drives
SK6812 on the ESP32-C3 via RMT with one memory block (48 symbols) and refills it from an
interrupt every ~30 µs. On a single core with Wi-Fi, the interrupt is sometimes late and the
LEDs latch corrupted bits. Espressif describes the same effect in the
[led_strip documentation](https://components.espressif.com/components/espressif/led_strip):
without DMA, a delayed RMT interrupt (e.g. Wi-Fi on the same core) corrupts the transfer.

ESPHome's `esp32_rmt_led_strip` uses 96 symbols on the C3 by default (both TX blocks), which
halves the refill rate. RMT DMA is only available on the ESP32-S3 and P4.

## Method

[tools/udp_test.py](../tools/udp_test.py) on a Mac in the same Wi-Fi sends diyHue Entertainment
frames (3 lights × 4 bytes) to UDP port 2100. Constant colors (LED 1–25 red, 26–55 green,
56–80 blue) make every bit error visible. An observer watched the strip.

- **Test C (60 s):** 50 frames/s, plus 300 × 1400-byte UDP packets/s to an unused port
  (~3.4 Mbit/s) and 5 HTTP requests/s to the ESPHome web server.
- **Endurance (10 min):** 25 frames/s with slowly moving colors (`--rainbow`), plus
  100 × 1400-byte packets/s and 1 HTTP request/s.
- Uptime, reset reason, received packets, free heap and loop time read from the web server.

Pitfall: an unlimited flood (~160 Mbit/s) congests the Wi-Fi so much that only 131 of 3000
frames arrived, so the LED output had almost nothing to do. The flood must be rate-limited.

## Results

| LED output | ESPHome | Test C: frames received | Test C: observed | 10 min run |
|---|---|---|---|---|
| `esp32_rmt_led_strip`, `rmt_symbols: 48` | 2026.10.2 | 2499 / 3000 (83 %) | heavy flicker, board unreachable for ~15 s (no reboot) | – |
| `esp32_rmt_led_strip`, `rmt_symbols: 96` | 2026.10.2 | 2959 / 3000 (98.6 %) | slight flicker on the first blue LEDs | – |
| `esp32_spi_led_strip` (SPI2 + DMA) | 2026.10.2 | 2737 and 2800 / 3000 (91–93 %) | no flicker, colors correct | smooth, 14 710 / 15 000 frames (98.1 %), heap stable |
| `esp32_spi_led_strip` (SPI2 + DMA) | 2026.11.0 | 2859 / 3000 (95.3 %) | no flicker, colors correct | – |
| `i2s_clockless_led_strip` (I2S + DMA) | 2026.11.0 | 2370 / 3000 (79 %) | no flicker, colors correct | smooth, 14 227 / 15 000 frames (94.8 %), heap stable |

The received-frame rate varies from run to run with the Wi-Fi conditions; do not rank the
outputs by it. No run caused a reboot.

Both DMA variants also passed a functional test of normal light control via the web server
API: RGB, white channel only, 3 s transition, turn off with transition. After turning off,
the MOSFET (`power_supply`) cut power to the whole strip, including the undriven LEDs. The
Entertainment timeout (1.5 s without frames) switches the strip off, and a new stream switches
it on again.

## Conclusions

- On the single-core ESP32-C3, an LED output that refills from an interrupt is not reliable
  under Wi-Fi load. More RMT memory (96 instead of 48 symbols) helps a lot, but does not
  fix it.
- With 48 symbols, the interrupt load also costs Wi-Fi packets.
- Any output that sends the frame by DMA solves it. `i2s_clockless_led_strip` uses
  2.5 ms DMA buffers, so its interrupt has ~2.5 ms of slack instead of ~60 µs.
- Not yet tested: a real stream from the diyHue bridge and the TV.
