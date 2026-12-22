# ESP32 Snake Console (IMP)

Firmware for a Snake game console built in C with **ESP-IDF** on an **ESP32 (Wemos D1 R32)** paired with the FIT BUT **Analog RGB LED Shield** (16×8 analog RGB LED matrix and 4 pushbuttons).

- **Demo video:** [Watch on FIT Nextcloud](https://nextcloud.fit.vutbr.cz/s/QNTiAjBwEBpwWE6)
- **Original documentation (Slovak):** [doc/dokumentace.pdf](doc/dokumentace.pdf) ([LaTeX source](doc/dokumentace.tex))

## Attribution

Developed as a course project for *Microprocessors and Embedded Systems (IMP)* at the Faculty of Information Technology, Brno University of Technology (FIT BUT).

- The Analog RGB LED Shield hardware/schematic and the base TLC5947 SPI driver (`main/tlc5947.h`, `main/tlc5947.c`) originate from course-provided materials.
- The display multiplexer, framebuffer, gamma scaling, and bitmap fonts (`main/display.h`, `main/display.c`), button debouncer (`main/buttons.h`, `main/buttons.c`), Snake state machine and visual effects (`main/snake.h`, `main/snake.c`), and application loop (`main/main.c`) are original implementation.

## How It Works

### Hardware & Pinout

The shield arranges 128 common-anode RGB LEDs in 16 columns by 8 rows. One column is powered at a time through a **74HCT154** 4-to-16 decoder and P-channel MOSFETs, while a **TLC5947** sinks 24 channels of 12-bit PWM (8 RGB LEDs per column, 288 bits / 36 bytes per column frame over SPI).

| Component | Signal | ESP32 GPIO | Role |
| --- | --- | --- | --- |
| 74HCT154 | `ADR0`–`ADR3` | 25, 17, 16, 27 | 4-bit active column address |
| 74HCT154 | `#EN` | 14 | Active-LOW column output enable |
| TLC5947 | `MOSI`, `SCLK` | 23, 18 | `SPI3_HOST` data & clock (30 MHz) |
| TLC5947 | `XLAT`, `#BLANK` | 13, 12 | Shift-register latch & output blanking |
| Buttons | `SW1`–`SW4` | 22, 21, 26, 4 | Active-LOW inputs with internal pull-ups |

### Firmware Architecture

| Module | Responsibility |
| --- | --- |
| `main/tlc5947.h/.c` | Packs 24×12-bit grayscale values MSB-first into a 36-byte frame, transmits over SPI, and pulses `BLANK`/`XLAT` (1 µs). |
| `main/display.h/.c` | Drives 60 Hz column multiplexing via `esp_timer` (1041 µs/column), double-buffered framebuffer with spinlock swap (`portMUX_TYPE`), integer quadratic gamma scaling (35% default brightness), and 3×5 / 4×5 digit fonts. |
| `main/buttons.h/.c` | Polls `SW1`–`SW4` with 25 ms software debouncing using `esp_timer_get_time()` and exposes edge-triggered `justPressed` masks. |
| `main/snake.h/.c` | 6-state FSM (`STATE_MENU`, `STATE_READY`, `STATE_PLAYING`, `STATE_PAUSED`, `STATE_GAME_OVER`, `STATE_VICTORY`), 2-slot relative turn queue, apple spawning, collision checks, and LED animations. |
| `main/main.c` | Initializes display, buttons, and game state, then runs a 50 Hz (`20 ms`) FreeRTOS loop via `vTaskDelayUntil`. |

To prevent ghosting between columns, each `onScanTick()` disables column power (`#EN = 1`), transmits and latches the next column into the TLC5947, updates `ADR0`–`ADR3`, and re-enables `#EN = 0`.

## Controls & Gameplay

| Button | Menu | Playing | Paused | Game Over / Victory |
| --- | --- | --- | --- | --- |
| `SW1` (GPIO 22) | Start match | Pause | Resume | Restart (after animation) |
| `SW2` (GPIO 21) | — | Return to menu | Return to menu | Return to menu |
| `SW3` (GPIO 26) | Decrease difficulty | Turn left (90°) | — | — |
| `SW4` (GPIO 4) | Increase difficulty | Turn right (90°) | — | — |

- **Difficulty levels:** 4 selectable speeds in the menu (step intervals: `360 ms`, `280 ms`, `200 ms`, `140 ms`; defaults to level 2).
- **Rules:** The snake starts at length 5 on a solid-walled 16×8 board. Eating a **blue apple** adds `+1` length; eating a **red (poison) apple** subtracts `-1` length and ends the game if length drops below 5. The red apple relocates every 22 non-eating steps and avoids spawning 1–2 cells directly in front of the head. Filling the board (or leaving no free cell for a blue apple) triggers the victory state. Score is `max(0, length - 5)`.
- **Visual effects:** Pulsing apples, 3×3 glow burst on eating/poisoning, turquoise wave traveling along the snake body after eating a blue apple, dimmed pause overlay with pulsing `||`, red border flash + dissolving snake on death followed by centered score, and an HSV rainbow animation on victory.

## Prerequisites & Build

- **Hardware:** Wemos D1 R32 (ESP32) + FIT BUT Analog RGB LED Shield
- **Toolchain:** [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/) (developed and tested with v6.1.1) and CMake ≥ 3.16
- On Linux, ensure your user has serial port permissions (e.g., member of the `dialout` group).

Build and flash from the repository root with your ESP-IDF environment sourced:

```bash
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

The serial monitor prints `ESP_LOGI` diagnostics for button presses, match start, apple events, collisions, and score.

## Verification

There is no automated unit-test suite in this repository. Firmware was verified by compiling cleanly for `esp32` under ESP-IDF and testing on physical Wemos D1 R32 + Analog RGB LED Shield hardware (60 Hz flicker/ghosting-free scan, button debouncing, all FSM transitions, growth/shrink/relocation rules, wall/self collisions, score rendering, and visual effects).

## Limitations & Design Decisions

- **Shield-specific wiring:** GPIO pin assignments and TLC5947 row channel mappings (`MAP_R`, `MAP_G`, `MAP_B`) are hardcoded for the FIT BUT Analog RGB LED Shield.
- **Fixed runtime brightness:** Global brightness defaults to 35% (`setBrightness()` is implemented in `display.c` but not exposed in the menu UI).
- **No persistence or wireless control:** High scores are not saved to NVS across resets, and Wi-Fi/BLE remote control is not implemented.
- **Unused starter helper:** `tlc5947_u8_to_u12_gamma()` from the course-provided TLC5947 driver is unused; `display.c` applies its own quadratic gamma + brightness scaling in `scaleChannel()`.

## References

- Texas Instruments, *TLC5947 24-Channel, 12-Bit PWM LED Driver Datasheet* (SBVS114)
- Nexperia, *74HC154 / 74HCT154 4-to-16 Line Decoder/Demultiplexer Datasheet*
- Espressif Systems, *ESP-IDF Programming Guide (ESP32)*
