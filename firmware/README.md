# Firmware ADAM

Firmware ESP32 untuk robot ADAM, dibangun dengan **PlatformIO + ESP-IDF**. Seluruh perintah dalam dokumen ini dijalankan dari direktori `firmware/`.

## Prasyarat

- **PlatformIO Core** (`pio`) versi terbaru, atau ekstensi PlatformIO di VS Code.
- Board **ESP32** dengan flash **4 MB** (board `esp32dev`).
- Kabel USB data dan akses ke port serial board (`/dev/ttyUSB0` atau `/dev/ttyACM0` di Linux, `/dev/cu.usbserial-*` di macOS, `COM3` di Windows).
- Koneksi internet saat build pertama, karena PlatformIO akan mengunduh framework ESP-IDF.

Cek board dan port yang terdeteksi:

```bash
pio device list
```

Seluruh perintah di bawah memakai PlatformIO Core CLI (`pio`). Jika memakai ekstensi PlatformIO di VS Code tanpa `pio` di `PATH`, perintah dapat dijalankan dari terminal PlatformIO atau melalui tombol **Build/Upload/Monitor** di panel **Project Tasks**. Toolchain ESP-IDF dikelola oleh PlatformIO sehingga pengaturan `PATH` manual tidak diperlukan.

## Cara Menjalankan

### 1. Siapkan file kredensial

`nvs_data.csv` tidak disimpan di Git. Untuk inisialisasi, salin `nvs_data.csv.example` menjadi `nvs_data.csv` melalui file manager atau perintah sesuai sistem operasi:

```bash
# Linux/macOS
cp nvs_data.csv.example nvs_data.csv

# Windows (Command Prompt/PowerShell)
copy nvs_data.csv.example nvs_data.csv
```

Kemudian isi kredensial pada file tersebut.

Detail key dan cara memperbaruinya ada di bagian [Update Credentials](#update-credentials).

### 2. Build firmware

```bash
pio run -e default
```

### 3. Upload firmware ke board

```bash
pio run -e default -t upload
```

Target `upload` menulis bootloader, partition table, dan aplikasi. **NVS tidak ikut ditulis**, sehingga board baru atau board yang baru dihapus memerlukan langkah berikutnya.

### 4. Flash kredensial ke NVS

```bash
pio run -e default -t upload_nvs_bin
```

Perintah ini membuat image NVS dari `nvs_data.csv`, lalu menuliskannya ke partisi NVS pada offset `0x9000`.

Urutan untuk board baru:

```bash
# salin dan edit nvs_data.csv terlebih dahulu
pio run -e default -t upload
pio run -e default -t upload_nvs_bin
```

Setelah itu, tekan tombol **EN/RST** pada board atau sambungkan ulang USB agar firmware membaca kredensial terbaru.

### Port serial

PlatformIO biasanya memilih port secara otomatis jika hanya satu board terhubung. Jika beberapa board terhubung, periksa port yang tersedia lalu tambahkan opsi berikut:

```bash
pio device list
pio run -e default -t upload --upload-port <PORT>
pio run -e default -t upload_nvs_bin --upload-port <PORT>
pio device monitor -e default --port <PORT>
```

Ganti `<PORT>` (tanpa tanda kurung) dengan port board. Contoh format: `/dev/ttyUSB0` atau `/dev/ttyACM0` di Linux, `/dev/cu.usbserial-*` di macOS, dan `COM3` di Windows.

## Cara Memonitor

Monitor serial bawaan PlatformIO menggunakan baudrate `115200` dan filter waktu dari `platformio.ini`:

```bash
pio device monitor -e default
```

Jika ada lebih dari satu board, tentukan port seperti pada bagian [Port serial](#port-serial). Monitor dihentikan dengan `Ctrl+C`.

Log yang menandakan boot dan koneksi berhasil adalah sebagai berikut:

```text
I (...) main: Startup...
I (...) wifi: Got IP: 192.168.1.10
I (...) graph_fetch: graph v1 installed: 676 bytes
I (...) mqtt: MQTT connected
```

Jika muncul pesan seperti berikut, NVS belum berisi kredensial yang benar:

```text
E (...) wifi: No SSID in NVS - flash the NVS partition first
E (...) mqtt: Failed to open NVS namespace mqtt: ESP_ERR_NVS_NOT_FOUND
```

Setelah firmware online, telemetri robot dapat dilihat dari dashboard web gateway. Untuk pemeriksaan tingkat firmware, gunakan monitor serial di atas.

## Update Credentials

Semua kredensial disimpan di **NVS**, bukan di source code:

- WiFi SSID dan password
- URI, username, dan password broker MQTT
- URL gateway untuk mengunduh graf

File yang diedit adalah `nvs_data.csv` (gitignored). Nama key, namespace, tipe, dan encoding pada baris yang sudah ada tidak boleh diubah.

### Key yang perlu diisi

| Key | Isi |
| :--- | :--- |
| `sta.ssid` | SSID WiFi |
| `sta.pswd` | Password WiFi |
| `mqtt.uri` | URI broker, misalnya `wss://broker.example.invalid/mqtt` atau `mqtts://broker.example.invalid:8883` |
| `mqtt.username` | Username MQTT robot |
| `mqtt.password` | Password MQTT robot |
| `server.url` | Base URL gateway, misalnya `https://gateway.example.invalid` (tanpa `/graph.bin`) |

Catatan:

- `server.url` hanya berisi base URL. Firmware menambahkan `/graph.bin` sendiri.
- Panjang SSID maksimal 32 byte dan password WiFi maksimal 64 byte; encoding `blob_sz_fill(32;0x00)` dan `blob_fill(64;0x00)` tidak boleh diubah.
- Nilai MQTT dan `server.url` dibaca sebagai string dengan buffer 256 byte, sehingga panjangnya perlu dijaga di bawah 256 byte.
- `nvs.net80211`, `mqtt`, dan `server` adalah nama namespace. Baris tersebut tidak boleh dihapus.

### Langkah update

1. Edit `nvs_data.csv`.
2. Simpan file.
3. Flash ulang hanya partisi NVS:

   ```bash
   pio run -e default -t upload_nvs_bin
   ```

4. Restart board (tombol **EN/RST** atau cabut-pasang USB).

Yang terjadi saat update:

- Hanya partisi NVS yang ditimpa; firmware/aplikasi tidak berubah.
- Upload firmware biasa (`pio run -t upload`) **tidak** mengubah kredensial.
- Jika memakai image gabungan `firmware.merged.bin`, image tersebut berisi NVS dari `nvs_data.csv` saat `merge_bin` dijalankan. `merge_bin` perlu dijalankan ulang setelah kredensial diubah.

## Target dan Environment

### Environment

Semua environment mewarisi pengaturan dari bagian `[env]` di `platformio.ini`. File `sdkconfig.defaults` disalin otomatis menjadi `sdkconfig.<env>` saat build; file hasil salinan tidak perlu diedit secara manual.

| Env | Build | Flag khusus | Kegunaan |
| :--- | :--- | :--- | :--- |
| `default` | release | - | Firmware produksi untuk robot sebenarnya. |
| `debug` | debug | `ADAM_GRAPH_FALLBACK_DUMMY`, `ADAM_SENSOR_MOCK` | Semua sensor disimulasikan dan graf memakai dummy jika fetch gagal. Tetap memakai WiFi dan MQTT asli. |
| `debug-graph-dummy` | debug | `ADAM_GRAPH_FALLBACK_DUMMY` | Hardware asli, tetapi graf dummy dipakai jika WiFi/fetch gagal. |
| `debug-sensor-mock` | debug | `ADAM_SENSOR_MOCK` | Sensor disimulasikan; graf tetap diunduh dari gateway. Cocok untuk menguji navigasi tanpa hardware sensor. |
| `control-demo` | debug | `ADAM_CONTROL_DEMO` | Console interaktif lewat serial untuk motor L298N, servo tutup tempat sampah, dan pembacaan sensor. Motor diam dan servo tertutup sampai ada perintah; belok memakai `motor_turn_to_heading()` dan kalibrasi `motor.c`. Bisa mengikuti garis lalu berhenti dan belok kiri di node (`ikut`). Tanpa WiFi, MQTT, dan navigasi. |

Contoh build dan upload:

```bash
pio run -e debug -t upload
pio run -e debug-sensor-mock -t upload
pio run -e debug-graph-dummy -t upload
pio run -e control-demo -t upload
```

### Demo kontrol interaktif (`control-demo`)

Build dan upload environment `control-demo`, lalu buka monitor serial:

```bash
pio run -e control-demo -t upload
pio device monitor -e control-demo
```

Saat boot, motor **tidak bergerak** dan servo **tertutup**. Semua aksi dikirim sebagai perintah lewat console: motor, servo, maupun sensor. Ketik perintah di monitor lalu tekan Enter; balasan dan prompt `adam>` muncul di monitor yang sama.

| Perintah | Fungsi |
| :--- | :--- |
| `help` | Daftar perintah. |
| `maju <ms> [duty]` / `mundur <ms> [duty]` | Jalan selama `<ms>` lalu berhenti otomatis; duty default 160. Contoh: `maju 100 180`. |
| `kiri` / `kanan` / `balik` | Perintah belok utama: kiri 90°, kanan 90°, balik 180°. Memakai `motor_turn_to_heading()` dan kalibrasi `motor.c`. |
| `ikut [durasi_ms]` | Ikuti garis dengan PID yang sama seperti executor. Saat node terdeteksi (penanda warna TCS3200 atau cabang), robot menunggu `approach`, berhenti, lalu belok kiri 90°. Jika garis berakhir dan penanda tidak terbaca, ujung garis dianggap node sehingga robot tetap belok kiri (bukan error). Tanpa argumen berjalan sampai node atau `stop`; dengan argumen berhenti otomatis setelah `<durasi_ms>`. |
| `stop` | Hentikan motor dan batalkan auto-stop. |
| `status` / `heading` | Lihat keadaan motor dan arah hadap (`DIR_NORTH`, dll). |
| `speed <duty>` | Ubah duty default untuk `maju`/`mundur`. |
| `cal` | Tampilkan kalibrasi aktif. |
| `cal <field> <nilai>` | Ubah kalibrasi saat runtime: `s90`, `su` (duty belok 90°/180°), `t90`, `tu` (durasi ms), `pre`, `post` (jeda sebelum/sesudah belok, ms), `approach` (jeda tetap mengikuti garis setelah node terdeteksi sebelum berhenti, ms). |
| `cal reset` | Kembalikan kalibrasi ke nilai default di `motor.c`. |
| `servo` | Tampilkan status servo: sudut aktif, duty PWM yang sedang aktif di hardware, lebar pulsa (µs), dan frekuensi timer LEDC. |
| `servo open` / `servo close` | Buka (90°) atau tutup (0°) tutup tempat sampah; sudut diambil dari `DWELL_SERVO_OPEN_DEG` dan `DWELL_SERVO_CLOSE_DEG` di `dwell.h`. |
| `servo test` | Sweep penuh 0° → 180° → 0° (10° tiap 30 ms) lalu kembali tertutup; memblokir console sekitar 1 detik. Untuk memverifikasi servo benar-benar bergerak. |
| `servo pin` | Ukur pulsa nyata di GPIO23 selama 100 ms (tanpa osiloskop): jumlah pulsa, lebar HIGH (µs), dan frekuensi. Membuktikan sinyal benar-benar keluar dari chip. |
| `servo <0-180>` | Atur sudut servo langsung (di-clamp ke rentang 0..180). Contoh: `servo 45`. |
| `sensor` / `sensor read` | Baca seluruh sensor lalu cetak satu baris: tiga kanal sensor garis (`1` = garis terdeteksi), penanda warna node, jarak HC-SR04, kapasitas sampah, sensor IR tangan, dan level baterai. |

Nilai yang diubah dengan `cal` hanya berlaku sampai board di-reset. `kiri`/`kanan` memakai `s90` + `t90`, sedangkan `balik` memakai `su` + `tu`. Jika `t90` sudah diubah (misalnya menjadi 2000 ms), sesuaikan juga `tu` — nilai default `tu` masih 850 ms dan biasanya terlalu pendek untuk putar balik. `approach` dipakai firmware navigasi (executor) dan mode `ikut` control-demo: robot tetap mengikuti garis selama nilai ini sebelum berhenti di node. Saat jendela approach aktif, batas `LINE_LOST` (500 ms) otomatis ditambah sebesar `approach`, sehingga timeout garis hilang selalu lebih besar daripada durasi approach. Mode `ikut` memakai sensor garis dan penanda warna sungguhan, jadi kedua sensor harus terpasang.

Setelah mendapat nilai yang pas, hardcode kembali konstanta `TURN_SPEED_90`, `TURN_SPEED_UTURN`, `TURN_TIME_90_MS`, `TURN_TIME_UTURN_MS`, `TURN_PRE_SETTLE_MS`, `TURN_POST_SETTLE_MS`, dan `NODE_APPROACH_MS` di `firmware/src/motor.c`.

Contoh sesi:

```text
adam> maju 2000 255
adam> kanan
adam> cal tu 4000
adam> balik
adam> cal
adam> cal reset
adam> sensor
adam> servo open
adam> servo 45
adam> servo close
```

### Catatan perilaku mock

- `ADAM_SENSOR_MOCK` mensimulasikan sensor garis, marker warna, IR tangan, kapasitas sampah, dan baterai. Motor tetap memakai driver asli.
- `ADAM_GRAPH_FALLBACK_DUMMY` hanya menjadi fallback. Firmware tetap mencoba WiFi dan `GET /graph.bin`; graf dummy digunakan hanya jika WiFi tidak mendapat IP atau fetch gagal setelah 3 percobaan.
- `debug` tetap membutuhkan WiFi dan broker MQTT untuk terhubung. Tanpa WiFi, Robot hanya memakai graf dummy dan tidak dapat menerima perintah.

### Target dan Perintah PlatformIO

| Target | Perintah | Fungsi |
| :--- | :--- | :--- |
| `upload` | `pio run -e <env> -t upload` | Build lalu flash bootloader, partition table, dan aplikasi. NVS tidak disentuh. |
| `upload_nvs_bin` | `pio run -e <env> -t upload_nvs_bin` | Generate NVS dari `nvs_data.csv` lalu flash ke offset `0x9000`. |
| `generate_nvs_bin` | `pio run -e <env> -t generate_nvs_bin` | Hanya membuat `.pio/build/<env>/nvs_data.bin` tanpa flash. |
| `merge_bin` | `pio run -e <env> -t merge_bin` | Membuat `.pio/build/<env>/firmware.merged.bin` berisi bootloader, partition table, aplikasi, dan NVS. |
| `clean` | `pio run -e <env> -t clean` | Menghapus hasil build environment tersebut. |
| `check` | `pio check -e <env>` | Menjalankan pemeriksaan `clang-tidy`. |

Contoh membuat image gabungan:

```bash
pio run -e default -t merge_bin
```

Hasilnya dapat di-flash penuh mulai alamat `0x0`. Gunakan `esptool` yang dikelola PlatformIO agar tidak bergantung pada lokasi instalasi di setiap sistem operasi:

```bash
pio pkg exec --package "tool-esptoolpy" -- esptool.py --chip esp32 --port <PORT> --baud 460800 write_flash 0x0 .pio/build/default/firmware.merged.bin
```

Ganti `<PORT>` dengan port board, misalnya `/dev/ttyUSB0`, `/dev/cu.usbserial-*`, atau `COM3`.
