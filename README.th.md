# CustodyBox

[English](README.md) | **ภาษาไทย**

กล่องล็อกบน STM32F411RE ที่เปิดด้วย **จังหวะเคาะ** แทนรหัสตัวเลข และเฝ้าดูของข้างในตลอดเวลาที่ปิดอยู่ บอกได้ว่าฝาเคยถูกงัดหรือไม่ และของข้างในเคยร้อนเกิน โดนแสงมากเกิน หรือถูกกระแทกบ่อยเกินไปหรือไม่

เขียนแบบ CMSIS register-level ทั้งหมด ไม่ใช้ HAL ไม่ใช้ floating point และไม่ใช้ dynamic memory

![เดโมตอนถูกงัด: ซ้ายคือบอร์ดจริง ขวาคือ web console](docs/images/demo.jpg)

[วิดีโอเดโม (2:34)](slide_and_Demo/CustodyBox_demo.mp4) · [System Design v9.6 (PDF)](slide_and_Demo/Custody%20Box%20%E2%80%93%20System%20Design%20%28v9.6%29.pdf) · [สไลด์ (PDF)](slide_and_Demo/CustodyBox%20S1%20G1.pdf)

## ทำอะไรได้บ้าง

- **เปิดด้วยจังหวะ** รหัสคือการเคาะ 3–9 ครั้ง ระบบเก็บแต่ละช่วงห่างเป็นสัดส่วนของเวลารวม จังหวะเดิมจึงผ่านไม่ว่าจะเคาะเร็วหรือช้า แต่ละสัดส่วนคลาดได้ไม่เกิน 20%
- **ตรวจจับการงัด** รวมแรงสั่น (piezo) กับแสง (LDR) เป็นคะแนนเดียว แบ่งเป็น `CALM`, `ALERT` และ `BREACH` แรงสั่นอย่างเดียวไปไม่ถึง `BREACH` การยกกล่องไปมาจึงไม่ทำให้ไซเรนดัง
- **ดูแลตามประเภทของ** มี 4 profile ที่กำหนดกฎต่างกัน และสรุปผลเป็น `INTACT`, `WARN` หรือ `BROKEN`
- **กันการเดารหัส** เคาะผิดซ้ำจะโดน lockout 10, 20, 40 แล้ว 80 วินาที
- **Fail-secure** รหัสเก็บใน flash พร้อม CRC-32 หลัง reset ทุกแบบ รวมถึง watchdog reset กล่องที่มีรหัสจะเริ่มในสถานะล็อกเสมอ

### Item profiles

| Profile | อุณหภูมิ | แสง | แรงกระแทก | เคาะผิดได้กี่ครั้งก่อน lockout |
|---|---|---|---|---|
| GENERAL | 15–32 °C อยู่นอกช่วงครบ 60 วินาที = `BROKEN` | – | – | 3 |
| MEDICINE | 2–30 °C อยู่นอกช่วงครบ 20 วินาที = `BROKEN` | โดนแสงรวม 30 วินาที = `WARN` | – | 3 |
| FRAGILE | ไม่เฝ้า | – | ครบ 3 ครั้ง = `WARN` | 3 |
| VALUABLES | ไม่เฝ้า | แสงเข้าทันทีตอนซีล = `BREACH` | – | 2 |

ทุก profile ตรวจจับการงัดเสมอ และเมื่ออยู่ใน `ALERT` หรือ `BREACH` เคาะผิดครั้งเดียวก็โดน lockout

## Hardware

Nucleo-F411RE กับ Training Shield 1 (Rev 02.00) ส่วน piezo, buzzer, servo และ OLED ต่อเพิ่มเอง

| อุปกรณ์ | ขา | Peripheral |
|---|---|---|
| Piezo module | PC0 | ADC1_IN10 |
| Potentiometer (ความไวการเคาะ) | PA4 | ADC1_IN4 |
| LDR (ฝา / แสง) | PA1 | ADC1_IN1 |
| NTC 10 kΩ (อุณหภูมิ) | PA0 | ADC1_IN0 |
| Servo SG90 (กลอน) | PB7 | TIM4_CH2 |
| Passive buzzer | PB0 | TIM3_CH3 |
| OLED SSD1306 128×64 | PB8 SCL, PB9 SDA | I2C1 |
| ปุ่ม ENROLL / CANCEL / RESEAL / CALIB | PA10 / PB3 / PB5 / PB4 | EXTI 10 / 3 / 5 / 4 |
| LED น้ำเงิน / แดง / เหลือง / เขียว | PA5 / PA6 / PA7 / PB6 | GPIO |
| 7-segment (BCD bit 0–3) | PC7, PA8, PB10, PA9 | GPIO |
| Serial ไป PC | PA2 TX, PA3 RX | USART2, 115200 8N1 |

## ทำงานอย่างไร

![Block diagram](docs/images/block-diagram.png)

TIM2 สั่ง ADC1 แปลงค่าที่ 2 kHz แล้ว DMA2 ย้ายค่า sensor ทั้ง 4 ช่องลง RAM เอง CPU จึงถูก interrupt แค่ครั้งเดียวทุก 8 ms จากนั้น main loop แปลง sample เป็นการเคาะ แสง และอุณหภูมิ ตัดสินใจ แล้วอัปเดต output โค้ดชั้น application ไม่แตะ register เลย มีแต่ `Drivers_App/` ที่แตะ

ตัวล็อกเป็น state machine มี 8 states และ 19 transitions ตารางเต็มอยู่ต้นไฟล์ [`fsm_lock.c`](CustodyBox/App/fsm_lock.c)

![Lock state machine](docs/images/fsm.png)

เมื่อถูกงัด ไซเรนจะดังอย่างน้อย 5 วินาที การปิดฝาจะพักเสียงไว้ 15 วินาทีให้เจ้าของเคาะรหัส ถ้าไม่มีรหัสที่ถูกต้อง ไซเรนจะดังต่อ

![Siren cycle](docs/images/siren-cycle.png)

## โครงสร้าง repository

```text
CustodyBox/          โปรเจกต์ STM32CubeIDE
├── App/             logic ของแอป (main.c, FSM, knock, threat, custody, UI)
├── Drivers_App/     driver ระดับ register
├── Src/, Startup/   system calls และ startup code
└── *.ld             linker scripts
docs/images/         ภาพที่ใช้ใน README
slide_and_Demo/      สไลด์ เอกสาร system design และวิดีโอเดโม
web_console/         dashboard บน browser สำหรับอ่าน serial log
```

ค่าที่ปรับได้ทั้งหมดอยู่ใน [`app_config.h`](CustodyBox/App/app_config.h) พร้อมหมายเหตุว่าค่าไหนวัดจากอุปกรณ์จริง

## Build และ flash

ต้องมี STM32CubeIDE และ CMSIS headers ซึ่ง **ไม่ได้รวมไว้** ใน repo นี้: [CMSIS Core](https://github.com/ARM-software/CMSIS_5) และ [CMSIS Device F4](https://github.com/STMicroelectronics/cmsis-device-f4)

1. Clone repository นี้
2. ใน STM32CubeIDE เลือก **File → Import → Existing Projects into Workspace** แล้วเลือกโฟลเดอร์ `CustodyBox`
3. เปิด **Project → Properties → C/C++ Build → Settings → MCU GCC Compiler → Include paths** มี 2 path ที่ชี้ไปยังเครื่องของผู้เขียน ให้แก้เป็น `CMSIS/Core/Include` และ `cmsis-device-f4/Include` ในเครื่องของคุณ
4. Build แบบ **Debug** แล้วรันลงบอร์ดผ่าน ST-Link

ทุกครั้งที่ flash เฟิร์มแวร์ใหม่ รหัสเดิมจะถูกลืม และเริ่มที่ `WELCOME`

## วิธีใช้งาน

| สิ่งที่ต้องการ | วิธีทำ |
|---|---|
| ตั้งรหัส | กด ENROLL ค้าง 3 วินาที เคาะจังหวะ แล้วเคาะซ้ำเพื่อยืนยัน ถ้าจะเปลี่ยนรหัสต้องปลดล็อกก่อน |
| ปลดล็อก | เคาะจังหวะ |
| ล็อก | ปิดฝาแล้วรอ 10 วินาที หรือกด RESEAL ตอนฝาปิด |
| เลือก profile | ตอนปลดล็อก กด CALIB เพื่อเลื่อน และ RESEAL เพื่อบันทึก |
| ดูรายงาน | ตอนล็อก กด CALIB |
| หยุดไซเรน | ปิดฝาแล้วเคาะรหัส กล่องจะยังล็อกอยู่ ต้องเคาะอีกครั้งเพื่อเปิด |

คีย์ทาง serial: `p` log ปกติ, `v` debug log พร้อม telemetry, `b` beep, `s` หยุดเสียง, `w` ทำให้เฟิร์มแวร์ค้างเพื่อสาธิต watchdog ถ้าจะเอา `w` ออก ให้ตั้ง `CFG_TEST_KEYS` เป็น `0`

## Web console

[`custodybox_console.html`](web_console/custodybox_console.html) เป็น dashboard หน้าเดียวที่อ่าน serial log ดาวน์โหลดแล้วเปิดใน Chrome หรือ Edge (ต้องใช้ Web Serial) จากนั้นกด **CONNECT** แล้วเลือก port ของบอร์ด ส่วน **DEMO** เล่นเหตุการณ์จำลองได้โดยไม่ต้องต่อบอร์ด

ไฟล์นี้เป็นเวอร์ชันก่อนหน้าตัวที่เห็นในวิดีโอเดโม เมื่อใช้กับเฟิร์มแวร์ v9.6 จะยังไม่รู้จักสถานะ `WELCOME` การพักไซเรน และการปิด alarm ด้วยรหัส หน้าจอจึงอาจค้างที่ `ALARM` ทั้งที่ไซเรนหยุดแล้ว

## ข้อจำกัด

- ประวัติการงัดอยู่ใน RAM และหายเมื่อไฟดับ
- การตรวจฝาอาศัยแสง ถ้าเปิดกล่องในห้องที่มืดมากอาจตรวจไม่พบ
- อุณหภูมิสูงกว่าประมาณ 70 °C จะถูกอ่านเป็น sensor fault
- web console ใน repo นี้เก่ากว่าเฟิร์มแวร์ v9.6 (ดูหัวข้อ [Web console](#web-console))

## ผู้จัดทำ

โปรเจกต์วิชา EN813202 Microprocessors and Interfacing โดย ศรวัสย์ เหลาคม และ ปานชนก จงศิริ
