#!/usr/bin/env python3
"""Send diyHue Entertainment frames (4 bytes per light: number, R, G, B) to UDP port 2100.

Usage:
  python3 udp_test.py <ip> <hz> <seconds> [--rainbow] [--flood [--pps=N]]

By default all three lights get constant colors (red, green, blue), so every
corrupted bit on the LED data line shows up as visible flicker.
  --rainbow   slowly moving colors, closer to a TV picture
  --flood     extra Wi-Fi load: 1400-byte UDP packets to an unused port
  --pps=N     limit the flood to N packets/s. Without a limit the Wi-Fi is so
              congested that hardly any frame arrives, and the test is useless.
"""
import colorsys
import socket
import sys
import threading
import time

ip, hz, secs = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
rainbow = "--rainbow" in sys.argv
flood = "--flood" in sys.argv
flood_pps = next((int(a.split("=")[1]) for a in sys.argv if a.startswith("--pps=")), 0)

COLORS = [(0, 60, 0, 0), (1, 0, 60, 0), (2, 0, 0, 60)]
STATIC_PACKET = bytes(b for c in COLORS for b in c)

stop = time.time() + secs


def rainbow_packet(t):
    out = b""
    for light in range(3):
        r, g, b = colorsys.hsv_to_rgb((t / 20 + light / 3) % 1.0, 1.0, 0.25)
        out += bytes([light, int(r * 255), int(g * 255), int(b * 255)])
    return out


def flooder():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    junk = bytes(1400)
    n = 0
    while time.time() < stop:
        s.sendto(junk, (ip, 9999))
        n += 1
        if flood_pps:
            time.sleep(1.0 / flood_pps)
        elif n % 50 == 0:
            time.sleep(0.002)
    print(f"Flood: {n} packets of 1400 bytes")


if flood:
    threading.Thread(target=flooder, daemon=True).start()

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
period = 1.0 / hz
next_t = time.time()
sent = 0
while time.time() < stop:
    sock.sendto(rainbow_packet(time.time()) if rainbow else STATIC_PACKET, (ip, 2100))
    sent += 1
    next_t += period
    time.sleep(max(0, next_t - time.time()))
print(f"Sent {sent} Entertainment frames at {hz} Hz")
time.sleep(0.5)
