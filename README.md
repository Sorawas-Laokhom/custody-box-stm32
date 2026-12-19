# CustodyBox

**English** | [ภาษาไทย](README.th.md)

A lock box on the STM32F411RE that opens with a **knock rhythm** instead of a PIN, and watches over its contents while it is closed. It can tell you whether someone forced the lid, and whether the item inside got too hot, too much light or too many shocks.

Written at CMSIS register level: no HAL, no floating point, no dynamic memory.

![Break-in demo: hardware on the left, web console on the right](docs/images/demo.jpg)

[Demo video (2:34)](slide_and_Demo/CustodyBox_demo.mp4) · [System design v9.6 (PDF, Thai)](slide_and_Demo/Custody%20Box%20%E2%80%93%20System%20Design%20%28v9.6%29.pdf) · [Slides (PDF, Thai)](slide_and_Demo/CustodyBox%20S1%20G1.pdf)

## What it does

- **Opens by rhythm.** A key is 3–9 knocks. Each interval is stored as its share of the total time, so the same rhythm matches whether you knock it fast or slowly. Each share may differ by up to 20%.
- **Detects break-ins.** Vibration (piezo) and light (LDR) are combined into one threat score: `CALM`, `ALERT` or `BREACH`. Vibration alone can never reach `BREACH`, so carrying the box does not set off the siren.
- **Looks after the item.** Four profiles set the rules, and the result is a verdict: `INTACT`, `WARN` or `BROKEN`.
- **Slows down guessing.** Repeated wrong rhythms trigger a lockout of 10, 20, 40, then 80 s.
- **Fails secure.** The key is kept in flash with a CRC-32. After any reset, including a watchdog reset, a box with a key starts locked.

### Item profiles

| Profile | Temperature | Light | Shock | Wrong tries before lockout |
|---|---|---|---|---|
| GENERAL | 15–32 °C, `BROKEN` after 60 s outside | – | – | 3 |
| MEDICINE | 2–30 °C, `BROKEN` after 20 s outside | `WARN` after 30 s in total | – | 3 |
| FRAGILE | not watched | – | `WARN` after 3 shocks | 3 |
| VALUABLES | not watched | sudden light while sealed = `BREACH` | – | 2 |

Break-in detection is active in every profile. At `ALERT` or `BREACH`, one wrong rhythm causes a lockout.

## Hardware

Nucleo-F411RE with Training Shield 1 (Rev 02.00). The piezo, buzzer, servo and OLED are wired separately.

| Part | Pin | Peripheral |
|---|---|---|
| Piezo module | PC0 | ADC1_IN10 |
| Potentiometer (knock sensitivity) | PA4 | ADC1_IN4 |
| LDR (lid / light) | PA1 | ADC1_IN1 |
| NTC 10 kΩ (temperature) | PA0 | ADC1_IN0 |
| Servo SG90 (latch) | PB7 | TIM4_CH2 |
| Passive buzzer | PB0 | TIM3_CH3 |
| OLED SSD1306 128×64 | PB8 SCL, PB9 SDA | I2C1 |
| ENROLL / CANCEL / RESEAL / CALIB buttons | PA10 / PB3 / PB5 / PB4 | EXTI 10 / 3 / 5 / 4 |
| Blue / red / yellow / green LED | PA5 / PA6 / PA7 / PB6 | GPIO |
| 7-segment (BCD, bits 0–3) | PC7, PA8, PB10, PA9 | GPIO |
| Serial to PC | PA2 TX, PA3 RX | USART2, 115200 8N1 |

## How it works

![Block diagram](docs/images/block-diagram.png)

TIM2 triggers ADC1 at 2 kHz and DMA2 moves the four sensor channels to RAM, so the CPU gets one interrupt every 8 ms. The main loop turns samples into knocks, light and temperature, makes the decisions, then updates the outputs. Application modules never touch registers; only `Drivers_App/` does.

The lock itself is a state machine with 8 states and 19 transitions. The full table is at the top of [`fsm_lock.c`](CustodyBox/App/fsm_lock.c).

![Lock state machine](docs/images/fsm.png)

After a break-in the siren sounds for at least 5 s. Closing the lid pauses it for 15 s so the owner can knock the key; without the right key it starts again.

![Siren cycle](docs/images/siren-cycle.png)

## Repository layout

```text
CustodyBox/          STM32CubeIDE project
├── App/             application logic (main.c, FSM, knock, threat, custody, UI)
├── Drivers_App/     register-level drivers
├── Src/, Startup/   system calls and startup code
└── *.ld             linker scripts
docs/images/         images used in this README
slide_and_Demo/      slides, system design document, demo video
web_console/         browser dashboard for the serial log
```

Every tunable number is in [`app_config.h`](CustodyBox/App/app_config.h), with notes on which ones were measured on real hardware.

## Build and flash

You need STM32CubeIDE and the CMSIS headers, which are **not included** here: [CMSIS Core](https://github.com/ARM-software/CMSIS_5) and [CMSIS Device F4](https://github.com/STMicroelectronics/cmsis-device-f4).

1. Clone this repository.
2. In STM32CubeIDE, choose **File → Import → Existing Projects into Workspace** and select the `CustodyBox` folder.
3. Open **Project → Properties → C/C++ Build → Settings → MCU GCC Compiler → Include paths**. Two paths point to the original author's computer; change them to your own `CMSIS/Core/Include` and `cmsis-device-f4/Include`.
4. Build the **Debug** configuration, then run it on the board over ST-Link.

Newly flashed firmware always forgets the stored key and starts at `WELCOME`.

## Using the box

| Action | How |
|---|---|
| Set a key | Hold ENROLL for 3 s, knock the rhythm, then knock it again to confirm. To change a key, unlock the box first. |
| Unlock | Knock the rhythm |
| Lock | Close the lid and wait 10 s, or press RESEAL with the lid closed |
| Choose a profile | While unlocked, press CALIB to step through and RESEAL to save |
| See the report | While locked, press CALIB |
| Stop the siren | Close the lid and knock the key. The box stays locked; knock again to open it. |

Serial keys: `p` normal log, `v` debug log with telemetry, `b` beep, `s` stop sound, `w` hang the firmware on purpose to show the watchdog. Set `CFG_TEST_KEYS` to `0` to remove `w`.

## Web console

[`custodybox_console.html`](web_console/custodybox_console.html) is a single-page dashboard that reads the serial log. Download it and open it in Chrome or Edge (it needs Web Serial), then press **CONNECT** and pick the board's port. **DEMO** plays a simulated run without a board.

This file is an earlier version than the one in the demo video. With firmware v9.6 it does not recognise the `WELCOME` state, the siren pause or the alarm being switched off by the key, so it can keep showing `ALARM` after the siren has stopped.

## Known limits

- Break-in history is kept in RAM and is lost when power is removed.
- The lid sensor depends on light, so opening the box in a very dark room may not be detected.
- Temperatures above about 70 °C are read as a sensor fault.
- The web console in this repository is older than firmware v9.6 (see [Web console](#web-console)).

## Team

Project for EN813202 Microprocessors and Interfacing, by ศรวัสย์ เหลาคม (Sorawas Laokhom) and ปานชนก จงศิริ.
