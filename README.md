# Movado Museum Watch — Ultra-Low-Power AMOLED Timepiece for ESP32-S3

<p align="center">
  <img src="https://img.shields.io/badge/MCU-ESP32--S3%20(Xtensa%20LX7%20160MHz)-E7352C?style=for-the-badge&logo=espressif&logoColor=white" alt="ESP32-S3" />
  <img src="https://img.shields.io/badge/Board-Waveshare%20ESP32--S3--Touch--AMOLED--1.75C-0A66C2?style=for-the-badge" alt="Waveshare ESP32-S3-Touch-AMOLED-1.75C" />
  <img src="https://img.shields.io/badge/Display-CO5300%20466%C3%97466%20AMOLED%20(0x39%20AOD)-111111?style=for-the-badge" alt="CO5300 466x466 AMOLED" />
  <img src="https://img.shields.io/badge/Touch-CST9217%20Tap--to--Wake%20IRQ-2E7D32?style=for-the-badge" alt="CST9217 Touch" />
  <img src="https://img.shields.io/badge/IMU-QMI8658%20Live%20Metallic%20Sheen-6A1B9A?style=for-the-badge" alt="QMI8658 IMU" />
  <img src="https://img.shields.io/badge/Power-ESP32%20Light%20Sleep%20%2B%20CO5300%20Static%20GRAM-D84315?style=for-the-badge" alt="Ultra-Low Power" />
  <img src="https://img.shields.io/badge/Framework-ESP--IDF%20v5.5%20(C)-007ACC?style=for-the-badge" alt="ESP-IDF v5.5" />
</p>

<p align="center">
  An ultra-low-power <strong>Movado Museum</strong> fine timepiece engineered in bare-metal C for the circular 1.75" AMOLED <strong>Waveshare ESP32-S3-Touch-AMOLED-1.75C</strong> — featuring a pure <code>#000000</code> lacquer dial (<strong>&gt;96% OLED pixels off</strong>), analytically anti-aliased faceted Dauphine hands, a lathe-spun concave 12 o'clock Museum Sun Dot with live QMI8658 IMU specular light reflection, a silky <strong>~35 FPS Spring Drive</strong> sweeping second hand while awake, and a 2-stage <strong>ESP32-S3 Light Sleep + CO5300 Hardware <code>0x39</code> Eco 8-Color</strong> always-on power cascade.
</p>

> Part of the **Waveshare 1.75C 5-Slot Multiboot Suite** ([waveshare-175c-multiboot](https://github.com/keylimesoda/waveshare-175c-multiboot)) alongside [puck-playground-esp32s3](https://github.com/keylimesoda/puck-playground-esp32s3) and [gemini-live-puck-esp32s3](https://github.com/keylimesoda/gemini-live-puck-esp32s3). Works standalone or in `ota_4` with 1-tap switching.

---

## Gallery

| 18k Brushed Gold (Awake) | Mirror Platinum + Date Peek | 18k Rose Gold |
| :---: | :---: | :---: |
| ![18k Gold](docs/media/01_gold_awake.png) | ![Platinum Peek](docs/media/02_platinum_peek.png) | ![Rose Gold](docs/media/05_rose_gold.png) |

| Stealth Gunmetal | Solid Eco 8-Color (`CO5300 0x39`) | Instant Obsidian Drawer |
| :---: | :---: | :---: |
| ![Stealth](docs/media/06_stealth.png) | ![Eco 8-Color](docs/media/03_gold_eco8.png) | ![Control Drawer](docs/media/04_control_drawer.png) |

---

## Low-Power Architecture (~3–5 mA AOD)

Self-emissive AMOLED + Movado's iconic pitch-black dial is a natural match for ultra-low power:

1. **Awake (0s – 10s):** Full 16-bit metallic luster, live QMI8658 IMU specular highlight gliding across the concave Sun Dot and Dauphine facets, and a continuous **~35 FPS Spring Drive** sweeping second hand.
2. **Stage 1 — Full-Color Static AOD (10s – 2m 10s, default `AOD->ECO`):**
   - Smoothly dims the CO5300 (`0x51`), drops to pure 2-hand Museum dial (**3.5% lit pixels**), powers down the IMU & audio PA, holds LCD/Touch reset pins HIGH, and puts the ESP32-S3 into **hardware Light Sleep (`esp_light_sleep_start`)**.
   - The CO5300's internal `466×466` GRAM holds the image statically with **zero SPI traffic and 0 MHz CPU**.
   - Wakes silently at the top of each minute for ~25 ms to advance the minute hand (with a rotating ±2 px OLED burn-in shift), then immediately returns to Light Sleep.
3. **Stage 2 — Solid Eco 8-Color (`CO5300 0x39`, after 2 minutes idle):**
   - Automatically renders crisp solid 1-bit-calibrated hands & sun dot (**2.95% lit pixels**) and engages **CO5300 hardware Idle Mode (`0x39` `IDMON`)** for lowest possible display driving current, while continuing to update silently once per minute in ESP32-S3 Light Sleep.
4. **Optional `BLK SLEEP` (`0x28`/`0x10`):** Powers the AMOLED off completely (~1.2 mA floor) and wakes instantly on tap or button press with the exact current time drawn *before* the panel illuminates.
5. **Zero-Radio Timekeeping:** Auto-probes for an onboard `PCF85063` RTC (`I2C 0x51`); if not populated, runs a single one-shot Wi-Fi SNTP sync on boot (reading credentials from NVS namespace `"gpuck"`), saves to NVS, and calls `esp_wifi_stop()` + `esp_wifi_deinit()` so Wi-Fi burns **0 mA** during watch operation.

---

## Controls

| Gesture / Button | Action |
| --- | --- |
| **Tap Crystal (while asleep)** | Instant wake from Light Sleep / `0x39` Eco / `BLK SLEEP` |
| **Tap Crystal (while awake)** | Toggle fleeting 3.8s **Date & Battery micro-peek** (`SUN 27  86%`) at 6 o'clock |
| **Swipe Left / Right** | Cycle the 4 collector finishes (`18K GOLD → PLATINUM → ROSE GOLD → STEALTH`, saved to NVS) |
| **Swipe Up / Long-Press / `BOOT`** | Open the instant-response **Obsidian Control & App Switcher Drawer** |
| **Short `PWR` Press** | Immediately enter low-power static idle (or close drawer) |
| **`BOOT + PWR` Chord (~200 ms)** | Cycle to the next populated OTA firmware slot |

---

## Target Hardware Specifications

| Subsystem | Component / Spec | Details & Pinout |
| --- | --- | --- |
| **Processor (SoC)** | **Espressif ESP32-S3** (rev v0.2) | Xtensa LX7 @ **160 MHz** active / **Light Sleep** idle |
| **Memory** | **8 MB Octal PSRAM** + **32 MB QIO Flash** | 32-bit flash cache enabled (`ota_4` @ `0x1600000`) |
| **Display** | **CO5300** `466 × 466` Round AMOLED | QSPI @ 40 MHz (`CS=12`, `PCLK=38`, `D0..3=4,5,6,7`, `RST=1`, `X_GAP=6`), DCS `0x39`/`0x38`/`0x51`/`0x28`/`0x10` |
| **Touch Wake** | **CST9217** Capacitive Touch (I2C) | `SCL=14`, `SDA=15`, `RST=2`, `INT=11` (level-LOW Light Sleep wake) |
| **IMU** | **QMI8658** Accelerometer (I2C) | Low-ODR accel while awake for metallic sheen; disabled in Light Sleep |
| **RTC / PMIC** | **AXP2101** (`0x34`) + optional **PCF85063** (`0x51`) | Battery & USB telemetry; `SPK_PA` (`GPIO 46`) held LOW |

---

## Building, Flashing & Host Preview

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

# Render all 6 preview PNGs natively on Linux
mkdir -p tests/out
gcc -O2 -Wall -Wextra -Imain tests/test_watch_render.c main/watch_dial.c -lm -lz -o /tmp/test_watch_render
/tmp/test_watch_render
```

---

## License

MIT — see [LICENSE](LICENSE).
