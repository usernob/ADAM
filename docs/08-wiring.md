# 8. Wiring dan Pemetaan Pin

*Bagian dari spesifikasi Project ADAM - indeks: [README.md](../README.md)*

Dokumen ini menggabungkan pemetaan pin dan wiring fisik. Sumber kebenaran pin tetap `#define` di `src/motor.h` dan `src/sensors.h`; setiap perubahan pin fisik harus disinkronkan ke `#define` sebelum tabel ini diperbarui.

> **Peringatan:** jangan menghubungkan 5V ke pin `3V3` ESP32, jangan memberi daya ESP32 dari L298N 5V dan USB secara bersamaan, dan satukan semua GND.

## Skematik

![Skematik ADAM](adam.svg)

File sumber: `hardware/adam.kicad_sch` (KiCad 10). Ekspor: `docs/adam.svg` (inline) dan `docs/adam.pdf` (cetak/arsip).

## 8.1 Daftar komponen

| Komponen | Spesifikasi | Fungsi |
| :--- | :--- | :--- |
| ESP32 DevKit V1 38-pin | DOIT ESP32 DevKit V1 (ESP32-WROOM-32), flash 4MB | Kontroler utama |
| L298N | Modul driver motor | Driver motor kiri/kanan |
| Buck converter (Mini560) | Input sesuai baterai, output 5V, 2A | Daya ESP32, servo, HC-SR04 |
| Baterai | 2S Li-ion + BMS | Daya motor dan sistem |
| Fuse | 3-5A | Proteksi baterai |
| Switch | Saklar daya | On/off sistem |
| Resistor 1k | 1/4W | Seri ECHO HC-SR04 |
| Resistor 2k | 1/4W | Pembagi ECHO HC-SR04 |
| Resistor 10k (opsional) | 1/4W | Pull-up TCS3200 bila sinyal tidak stabil |
| Resistor 100k | 1/4W | Pembagi battery ADC |
| Resistor 47k | 1/4W | Pembagi battery ADC (2S) |
| Kapasitor 470uF/16V | elektrolitik | Dekat servo |
| Kapasitor 470uF/25V | elektrolitik | Opsional di L298N +12V |
| Kapasitor 100nF | keramik | Battery ADC / decoupling |
| BFD-1000 | 3 kanal dipakai | Sensor garis |
| TCS3200 | Modul sensor warna | Deteksi marker node |
| FC-51 | Sensor IR | Deteksi tangan |
| HC-SR04 | Ultrasonik 5V | Kapasitas sampah |
| Servo | 5V, 50Hz | Tutup tempat sampah |

## 8.2 Bus GND, 5V, dan 3V3

Gunakan satu titik pertemuan (terminal block atau rail breadboard) untuk setiap bus.

```text
GND BUS
├── Baterai -
├── BMS -
├── Buck IN-
├── Buck OUT-
├── L298N GND
├── ESP32 GND
├── BFD-1000 GND
├── TCS3200 GND
├── FC-51 GND
├── HC-SR04 GND
├── Servo GND
├── Kapasitor 470uF (-)
└── Kapasitor 100nF battery ADC (-)

5V BUS
├── Buck OUT+
├── ESP32 5V/VIN
├── Servo VCC
├── HC-SR04 VCC
└── L298N +5V (hanya kalau jumper 5V_EN dilepas)

3V3 BUS
├── ESP32 3V3
├── BFD-1000 VCC
├── TCS3200 VCC
├── FC-51 VCC
└── Pull-up 10k TCS3200 (opsional)
```

Jangan memberi beban besar (servo/motor) dari bus 3V3 ESP32. Bus 3V3 hanya untuk logic sensor.

## 8.3 Power input dan baterai

```text
Baterai + ──[FUSE 3-5A]──[SWITCH]──┬──► L298N +12V
                                    │
                                    └──► Buck IN+

Baterai - ─────────────────────────┬──► Buck IN-
                                    ├──► L298N GND
                                    └──► GND BUS

Buck OUT+ 5V ──────────────────────► 5V BUS
Buck OUT- ─────────────────────────► GND BUS
```

Langkah:

1. Pasang fuse dan switch di jalur positif baterai.
2. Sambungkan output switch ke `+12V` L298N dan ke `IN+` buck.
3. Sambungkan baterai negatif ke `IN-` buck, `GND` L298N, dan GND BUS.
4. Setel output buck ke **5.0V** sebelum menyambung ESP32. Kalau tidak punya multimeter, gunakan buck fixed 5V atau minta bantuan untuk menyetel.
5. Sambungkan `OUT+` buck ke 5V BUS dan `OUT-` ke GND BUS.

Catatan L298N:

- Kalau memakai regulator 5V onboard L298N, biarkan jumper `5V_EN` terpasang dan **jangan** sambungkan `+5V` L298N ke ESP32.
- Kalau ingin memberi 5V eksternal ke `+5V` L298N, lepas jumper `5V_EN` dulu, lalu sambungkan 5V BUS ke `+5V` L298N.
- Jangan pernah memberi 5V eksternal saat jumper `5V_EN` masih terpasang.

Kapasitor opsional di L298N:

```text
L298N +12V ──┬──► C1 470uF/25V (+)
             │
L298N GND ───┴──► C1 470uF/25V (-)
```

## 8.4 Power ESP32

```text
5V BUS ──────► ESP32 5V/VIN
GND BUS ─────► ESP32 GND
```

- Di diagram, kabel dari buck `OUT+` masuk ke **Rel 5V**, dan **Rel 5V** tersambung ke pin `VIN` ESP32.
- Jangan sambungkan 5V ke pin `3V3`.
- Jangan sambungkan baterai langsung ke `5V` atau `3V3`.
- Saat upload, lepas kabel 5V BUS dari ESP32 dan beri daya dari USB saja.
- Jangan mencolok USB dan 5V BUS ke ESP32 bersamaan.

## 8.5 Pemetaan pin

### L298N (PWM via LEDC)

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 14 | ENA | PWM out | Kecepatan motor kiri (LEDC channel 0) |
| 27 | IN1 | Out | Arah kiri 1 |
| 26 | IN2 | Out | Arah kiri 2 |
| 25 | IN3 | Out | Arah kanan 1 |
| 33 | IN4 | Out | Arah kanan 2 |
| 32 | ENB | PWM out | Kecepatan motor kanan (LEDC channel 1) |

PWM: frekuensi 1 kHz, resolusi 8-bit (duty 0-255), timer LEDC low-speed.

```text
ESP32 GPIO14 ──► L298N ENA
ESP32 GPIO27 ──► L298N IN1
ESP32 GPIO26 ──► L298N IN2
ESP32 GPIO25 ──► L298N IN3
ESP32 GPIO33 ──► L298N IN4
ESP32 GPIO32 ──► L298N ENB
ESP32 GND    ──► L298N GND

L298N OUT1 ──► Motor kiri +
L298N OUT2 ──► Motor kiri -
L298N OUT3 ──► Motor kanan +
L298N OUT4 ──► Motor kanan -
```

- Kalau arah motor terbalik, tukar dua kabel motor tersebut.
- Kalau modul punya jumper `ENA`/`ENB` yang mengikat enable ke 5V, lepas jumper-nya.
- Jangan menghubungkan pin GPIO ESP32 langsung ke 5V.

Kapasitor motor (opsional, membantu noise):

```text
Motor kiri  + ──┬──► C2 100nF
Motor kiri  - ──┴──► C2 100nF

Motor kanan + ──┬──► C3 100nF
Motor kanan - ──┴──► C3 100nF
```

### Sensor garis BFD-1000 (3 kanal aktif)

Modul BFD-1000 punya 5 channel output, tetapi firmware hanya memakai **3 channel** (kiri, tengah, kanan). Pola garis 3 bit: bit0 = kiri, bit1 = tengah, bit2 = kanan. Deteksi node sendiri dipicu color marker TCS3200, bukan pola `0b111` (lihat [02-graph.md bagian 2.3](02-graph.md#23-deteksi-fisik-node-color-marker--pola-garis)).

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 35 | Kiri | Input | Bit0 pola garis (OUT_2 BFD-1000) |
| 34 | Tengah | Input | Bit1 pola garis (OUT_3 BFD-1000) |
| 39 | Kanan | Input | Bit2 pola garis (OUT_4 BFD-1000) |

```text
ESP32 3V3 ──► BFD-1000 VCC
ESP32 GND ──► BFD-1000 GND

BFD-1000 OUT_2 (kiri)  ──► ESP32 GPIO35
BFD-1000 OUT_3 (tengah) ──► ESP32 GPIO34
BFD-1000 OUT_4 (kanan)  ──► ESP32 GPIO39
```

> **Pemetaan channel → GPIO** mengikuti wiring fisik (kabel lurus, 3 channel berdampingan): channel kiri (OUT_2) → GPIO35, tengah (OUT_3) → GPIO34, kanan (OUT_4) → GPIO39. Pemetaan ini disinkronkan dengan `SENSORS_PIN_LF_LEFT/MIDDLE/RIGHT` di `src/sensors.h` (35/34/39) dan bit pola garis `line[0..2]` di `executor.c`.
>
> **Polaritas:** output digital BFD-1000 aktif-*low* - `LOW` saat melihat garis hitam, `HIGH` di latar putih. Firmware membalik level ini di `sensors.c`; jika modul aktif-*high*, set `SENSORS_LINE_ACTIVE_LOW` ke `0`.
>
> **Catu daya:** `VCC` BFD-1000 wajib **3.3V**, bukan 5V, karena output digital mengikuti VCC.
>
> GPIO 34, 35, 39 adalah pin *input-only* tanpa pull internal; output BFD-1000 push-pull sehingga pull-up tidak diperlukan. Channel yang tidak dipakai dibiarkan.

### Sensor IR tangan FC-51

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 13 | OUT | Input | `LOW` = tangan/objek terdeteksi; memicu reset dwell timer |

```text
ESP32 3V3 ──► FC-51 VCC
ESP32 GND ──► FC-51 GND
FC-51 OUT ──► ESP32 GPIO13
```

Sensor ini dipasang di dekat area bukaan tempat sampah, bukan di bawah robot. Gunakan VCC 3.3V agar output digitalnya juga 3.3V; kalau memakai VCC 5V, output harus lewat divider sebelum masuk GPIO13.

### Sensor warna TCS3200

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 19 | S0 | Out | Skala frekuensi out - bitrate 20% (`S0=H`, `S1=L`) |
| 18 | S1 | Out | Skala frekuensi out |
| 5 | S2 | Out | Pilih filter (R/G/B) |
| 17 | S3 | Out | Pilih filter (R/G/B) |
| 16 | OUT | Input | Keluaran frekuensi warna (pull-up enable) |

```text
ESP32 3V3 ──► TCS3200 VCC
ESP32 GND ──► TCS3200 GND

ESP32 GPIO19 ──► TCS3200 S0
ESP32 GPIO18 ──► TCS3200 S1
ESP32 GPIO5  ──► TCS3200 S2
ESP32 GPIO17 ──► TCS3200 S3
ESP32 GPIO16 ◄── TCS3200 OUT
```

Pull-up OUT (opsional, bila sinyal tidak stabil):

```text
ESP32 3V3 ──[R 10k]──┬──► ESP32 GPIO16
                     │
                     └──► TCS3200 OUT
```

TCS3200 dipasang di atas garis hitam dan menjadi detektor utama node: di atas garis biasa sensor melihat hitam (pulsa panjang), sedangkan pada color marker sensor melihat warna terang (pulsa pendek). VCC 3.3V agar output aman untuk ESP32.

### Ultrasonik HC-SR04

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 4 | TRIG | Out | Trigger pulse |
| 15 | ECHO | Input | Echo (pull-up enable, dengan divider 1k/2k karena output 5V) |

HC-SR04 memakai 5V, tetapi `ECHO` mengeluarkan 5V. GPIO ESP32 hanya aman sampai 3.3V, jadi wajib divider.

```text
HC-SR04 VCC  ──► 5V BUS
HC-SR04 GND  ──► GND BUS
HC-SR04 TRIG ──► ESP32 GPIO4

HC-SR04 ECHO ──[R1 1k]── Titik A ──► ESP32 GPIO15
                           │
                        [R2 2k]
                           │
                          GND BUS
```

- `R1 1k` disambung seri dari ECHO ke Titik A.
- `R2 2k` disambung dari Titik A ke GND.
- GPIO15 disambung ke Titik A.
- Jangan sambung ECHO langsung ke GPIO15.

HC-SR04 dipasang di bagian atas wadah yang tetap dan mengukur jarak ke permukaan sampah. Kalibrasi `SENSORS_TRASH_EMPTY_CM` (dasar wadah, skala 0%) dan `SENSORS_TRASH_FULL_CM` (titik skala 100%), serta ambang `SENSORS_TRASH_FULL_PERCENT` (95%).

### Servo tutup

| GPIO | Sinyal | Arah | Keterangan |
| :--- | :--- | :--- | :--- |
| 23 | SIG | PWM out | 50 Hz, resolusi 14-bit, pulsa 500-2400 us; terbuka 90 derajat, tertutup 0 derajat |

Servo tidak boleh diberi daya dari pin 3V3 ESP32. Gunakan 5V dari buck.

```text
5V BUS ──┬──► Servo VCC
         │
       [C 470uF/16V]
         │
GND BUS ─┴──► Servo GND

ESP32 GPIO23 ──► Servo SIG
```

- Kaki positif kapasitor ke 5V, kaki negatif ke GND.
- Pasang sedekat mungkin dengan servo.
- Kalau servo bergetar atau ESP32 restart saat servo bergerak, tambahkan buck terpisah untuk servo atau kapasitor yang lebih besar.

### Battery ADC

Jangan sambungkan baterai langsung ke GPIO36. Gunakan divider, dan ambil tap dari terminal `+` baterai **sebelum fuse** seperti pada diagram.

```text
Baterai + ──[R1 100k]── Titik B ──► ESP32 GPIO36
                          │
                       [R2 47k]
                          │
                         GND BUS

Titik B ──[C1 100nF]── GND BUS
```

| Baterai | R1 | R2 | Tegangan maks di GPIO36 |
| :--- | :--- | :--- | :--- |
| 2S Li-ion (8.4V penuh) | 100k | 47k | sekitar 2.68V |

GPIO36 = ADC1_CH0. Pembacaan hanya memakai ADC1 karena ADC2 tidak dapat dipakai bersamaan WiFi aktif. Firmware saat ini memetakan ADC mentah ke 0-100%, belum mengonversi ke tegangan baterai; kalibrasi `sensors_get_battery_percent()` kalau ingin persentase akurat.

## 8.6 Pemetaan GPIO ke pin fisik (ESP32 DevKit V1 38-pin)

Sumber: pinout referensi ESP32 DevKit V1 38-pin (pinoutdb.org). **Gunakan nomor GPIO, bukan nomor pin fisik**, saat merakit dan menulis kode. Pin fisik hanya membantu mencari posisi kaki di board.

| GPIO | Pin fisik | Nama pin (referensi) | Tipe | Dipakai di proyek |
| :--- | :--- | :--- | :--- | :--- |
| 36 | 3 | VP | Analog (input-only) | Battery ADC (`SENSORS_PIN_BATTERY_ADC`) |
| 35 | 6 | IO35 | Analog (input-only) | BFD-1000 kiri (`SENSORS_PIN_LF_LEFT`) |
| 34 | 5 | IO34 | Analog (input-only) | BFD-1000 tengah (`SENSORS_PIN_LF_MIDDLE`) |
| 39 | 4 | VN | Analog (input-only) | BFD-1000 kanan (`SENSORS_PIN_LF_RIGHT`) |
| 32 | 7 | IO32 | Analog | Motor kanan PWM (`MOTOR_PIN_ENB`) |
| 33 | 8 | IO33 | Analog | Motor kanan arah (`MOTOR_PIN_IN4`) |
| 25 | 9 | IO25 | Analog | Motor kanan arah (`MOTOR_PIN_IN3`) |
| 26 | 10 | IO26 | Analog | Motor kiri arah (`MOTOR_PIN_IN2`) |
| 27 | 11 | IO27 | Analog | Motor kiri arah (`MOTOR_PIN_IN1`) |
| 14 | 12 | IO14 | Analog | Motor kiri PWM (`MOTOR_PIN_ENA`) |
| 13 | 15 | IO13 | Analog | Sensor tangan FC-51 (`SENSORS_PIN_HAND_IR`) |
| 23 | 21 | IO23 | Digital | Servo SIG |
| 22 | 22 | IO22 | Digital | (cadangan / I2C SCL) |
| 21 | 25 | IO21 | Digital | (cadangan / I2C SDA) |
| 19 | 27 | IO19 | Digital | TCS3200 S0 |
| 18 | 28 | IO18 | Digital | TCS3200 S1 |
| 5 | 29 | IO5 | Digital | TCS3200 S2 |
| 17 | 30 | IO17 | Digital | TCS3200 S3 |
| 16 | 31 | IO16 | Digital | TCS3200 OUT |
| 4 | 32 | IO4 | Analog | HC-SR04 TRIG |
| 2 | 34 | IO2 | Analog | Buzzer (`SENSORS_PIN_BUZZER`) |
| 15 | 35 | IO15 | Analog | HC-SR04 ECHO (strapping, harus HIGH saat boot) |

Pin flash `GPIO6-11` (pin fisik 16,17,18,36,37,38) tidak dipakai. Hindari memakai nomor pin fisik sebagai nomor GPIO.

## 8.7 Ringkasan kapasitor

| Kapasitor | Dipasang antara | Polaritas |
| :--- | :--- | :--- |
| 470uF/16V | 5V servo dan GND | elektrolitik, minus ke GND |
| 470uF/25V (opsional) | L298N +12V dan GND | elektrolitik, minus ke GND |
| 100nF | GPIO36 dan GND | keramik, tidak berpolaritas |
| 100nF (opsional) | VCC/GND TCS3200 | keramik |
| 100nF (opsional) | VCC/GND HC-SR04 | keramik |
| 100nF (opsional) | terminal motor | keramik |
