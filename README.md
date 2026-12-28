# Movado Museum Watch

<p align="center">
  <img src="docs/media/01_gold_awake.png" width="23%" alt="18K Yellow Gold" />
  <img src="docs/media/02_platinum_peek.png" width="23%" alt="Platinum 950" />
  <img src="docs/media/05_rose_gold.png" width="23%" alt="5N Swiss Rose Gold" />
  <img src="docs/media/06_stealth.png" width="23%" alt="Matte Blackboard Slate" />
</p>

<p align="center">
  An ultra-low-power <strong>Movado Museum Classic</strong> timepiece in bare-metal C for the circular 1.75" AMOLED <strong>Waveshare ESP32-S3-Touch-AMOLED-1.75C</strong> — pure <code>#000000</code> lacquer dial (~96% OLED pixels off), physically-based <code>(n, k)</code> Fresnel metals &amp; Oren-Nayar Blackboard Slate, 4&times; Lanczos curved rim typography, ~38 FPS Spring Drive sweep, and 2-stage ESP32-S3 Light Sleep + CO5300 <code>0x39</code> Eco 8-Color AOD.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/ESP32--S3-160MHz-111111?style=flat-square&logo=espressif&logoColor=white" alt="ESP32-S3" />
  <img src="https://img.shields.io/badge/Waveshare-AMOLED--1.75C%20(CO5300)-111111?style=flat-square" alt="Waveshare 1.75C" />
  <img src="https://img.shields.io/badge/ESP--IDF-v5.5%20(C)-111111?style=flat-square" alt="ESP-IDF v5.5" />
</p>

> Part of the **Waveshare 1.75C 5-Slot Multiboot Suite** ([waveshare-175c-multiboot](https://github.com/keylimesoda/waveshare-175c-multiboot)) alongside [puck-playground-esp32s3](https://github.com/keylimesoda/puck-playground-esp32s3) and [gemini-live-puck-esp32s3](https://github.com/keylimesoda/gemini-live-puck-esp32s3). Works standalone or in `ota_4` with 1-tap switching.

---

## Always-On Eco Mode & Control Drawer

| Solid Eco 8-Color (`CO5300 0x39`) | Instant Obsidian Drawer |
| :---: | :---: |
| <img src="docs/media/03_gold_eco8.png" width="240" alt="Eco 8-Color" /> | <img src="docs/media/04_control_drawer.png" width="240" alt="Control Drawer" /> |

---

## Physically-Based Optics & Horological Craftsmanship (`watch_dial.c`)

- **Unified 11:40 Overhead Watch-Studio Lighting:** Every element on the dial — the concave 12 o'clock Museum Sun Dot (`25.5 px` radius), sculpted 36° two-plane Dauphine hour & minute hands, flush `4.2 px` center pin, and whisper-thin second hand — shares one locked studio softbox direction for consistent, museum-grade 3D relief with zero IMU power draw.
- **Exact Conductor Fresnel `(n, k)` + Multi-Bounce `F²` Cavity Warmth:** Evaluates unpolarized conductor Fresnel ($R_s, R_p$) at AMOLED narrowband primaries (`630 / 532 / 465 nm`) for **18K Yellow Gold**, **Platinum 950**, and **5N Rose Gold**, combining single-bounce mirror highlights with double-bounce `F²` metallic depth.
- **True Matte Blackboard Slate (`Oren-Nayar` + Cleaved Stone Grain):** Replaces the metallic BRDF entirely with an Oren-Nayar rough mineral diffuse model, ultra-fast integer cleaved-slate micro-grain (zero per-pixel trig → **38+ FPS**), and automatic `2.85×` dim-AOD luminance compensation so Black Slate stays legible in low-brightness AOD.
- **Khronos PBR Neutral Tone Mapping + 4×4 Bayer RGB565 Dithering:** Preserves exact metallic hue (zero ACES beige desaturation on gold) and eliminates 5-6-5 green/magenta stairstep banding in dark slate and subtle metallic gradients.
- **4× Lanczos Curved Rim Typography (`tools/bake_signature.py`):** Pre-bakes curved `SWISS  MOVADO  MADE` along `r = 217.5 px` using **Marcellus** (OFL flared humanist display) + **Noto Sans Medium** (OFL) into a compact `4.6 KB` alpha mask (`watch_sig_mask.h`).

---

## Low-Power Architecture (~3–5 mA AOD)

1. **Awake (0s – 10s):** Full physically-based metallic & slate rendering with a continuous **~38 FPS Spring Drive** sweeping second hand (`QMI8658` IMU & `SPK_PA` kept powered down to maximize battery and dedicate I2C to CST9217 touch).
2. **Stage 1 — Full-Color Static AOD (10s – 2m 10s, default `AOD->ECO`):**
   - Smoothly dims the CO5300 (`0x51`), drops to pure 2-hand Museum dial (~3.5% lit pixels; automatic dim luminance lift on Black Slate), holds LCD/Touch reset pins HIGH, and puts the ESP32-S3 into **hardware Light Sleep (`esp_light_sleep_start`)**.
   - CO5300's internal `466×466` GRAM holds the image statically with **zero SPI traffic and 0 MHz CPU**, waking silently once per minute (~25 ms) to advance the minute hand with a rotating ±2 px OLED burn-in orbit.
3. **Stage 2 — Solid Eco 8-Color (`CO5300 0x39`, after 2 minutes idle):**
   - Automatically switches to crisp solid 1-bit-calibrated hands & sun dot (**~3.1% lit pixels**) and engages **CO5300 hardware Idle Mode (`0x39` `IDMON`)** while continuing silent 1/min updates in Light Sleep.
4. **Optional `BLK SLEEP` (`0x28`/`0x10`):** Powers the AMOLED off completely (~1.2 mA floor) and wakes instantly on tap or button press with the current time rendered before illuminating.
5. **Zero-Radio Timekeeping:** Auto-probes for an onboard `PCF85063` RTC (`I2C 0x51`); otherwise performs a single one-shot Wi-Fi SNTP sync on boot (using NVS namespace `"gpuck"`), saves to NVS, and calls `esp_wifi_stop()` + `esp_wifi_deinit()`.

---

## Controls (Unit-Tested `watch_nav.c`)

| Gesture / Button | Action |
| --- | --- |
| **Tap / Swipe (while asleep)** | Instant wake from Light Sleep / `0x39` Eco / `BLK SLEEP` (restores `GPIO_INTR_NEGEDGE` cleanly on wake) |
| **Swipe Left / Right** | Cycle the 4 collector finishes (`18K GOLD → PLATINUM 950 → 5N ROSE GOLD → BLACK SLATE`, saved to NVS) |
| **Swipe Up / Long-Press / `BOOT`** | Open the instant-response **Obsidian Control & App Switcher Drawer** (shows Day, Date, Time & Battery %) |
| **Swipe Down / Tap Outside / `PWR`** | Close the Control Drawer cleanly |
| **Short `PWR` Press (on dial)** | Immediately enter low-power static idle |
| **`BOOT + PWR` Chord (`>= 280 ms`)** | Cycle to the next populated OTA firmware slot (quick chord toggles drawer cleanly once) |

---

## Target Hardware Specifications

| Subsystem | Component / Spec | Details & Pinout |
| --- | --- | --- |
| **Processor (SoC)** | **Espressif ESP32-S3** (rev v0.2) | Xtensa LX7 @ **160 MHz** active / **Light Sleep** idle |
| **Memory** | **8 MB Octal PSRAM** + **32 MB QIO Flash** | 32-bit flash cache enabled (`ota_4` @ `0x1600000`) |
| **Display** | **CO5300** `466 × 466` Round AMOLED | QSPI @ 40 MHz (`CS=12`, `PCLK=38`, `D0..3=4,5,6,7`, `RST=1`, `X_GAP=6`), DCS `0x39`/`0x38`/`0x51`/`0x28`/`0x10` |
| **Touch Controller** | **CST9217** Capacitive Touch (I2C) | Non-resetting 2ms-settle reader + Light Sleep wake (`SCL=14`, `SDA=15`, `RST=2`, `INT=11`) |
| **PMIC / RTC** | **AXP2101** (`0x34`) + optional **PCF85063** (`0x51`) | Battery & USB telemetry; `QMI8658` IMU & `SPK_PA` (`GPIO 46`) kept powered down |

---

## Building, Flashing & Automated Host Tests

```bash
# Build firmware (ESP-IDF v5.5 Docker)
docker run --rm -u "$(id -u):$(id -g)" \
  -v "$PWD":/work -w /work \
  espressif/idf:release-v5.5 \
  idf.py build

# Flash to ota_4 (0x1600000) in the 32 MB multiboot layout
docker run --rm --device=/dev/ttyACM0 \
  -v "$PWD/build":/w:ro \
  espressif/idf:release-v5.5 \
  python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after hard_reset write_flash \
  --flash_mode dio --flash_size 32MB --flash_freq 80m \
  0x1600000 /w/movado_watch.bin

# Run automated navigation & gesture scenario suite (7 scenarios: chords, wake, glitchy swipes)
gcc -O2 -Wall -Wextra -Imain tests/test_watch_nav.c main/watch_nav.c main/watch_dial.c -lm -o /tmp/test_watch_nav
/tmp/test_watch_nav

# Render all 6 preview PNGs natively on Linux
mkdir -p tests/out
gcc -O2 -Wall -Wextra -Imain tests/test_watch_render.c main/watch_dial.c -lm -lz -o /tmp/test_watch_render
/tmp/test_watch_render
```

---

## License

MIT — see [LICENSE](LICENSE).
