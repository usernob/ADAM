#ifndef SRC_DWELL_H
#define SRC_DWELL_H

#include "esp_err.h"
#include <stdint.h>

// Durasi dwell pada node tujuan (15 detik).
#define DWELL_TIME_MS 15000
// Batas keras untuk seluruh durasi dwell: sensor IR tangan dapat mengatur ulang timer 15 detik,
// tetapi tidak melewati total ini. Batas ini menjaga durasi dwell tetap wajar (queue FIFO)
// dan memastikan robot tidak terkunci dalam status DWELL selamanya.
#define DWELL_TOTAL_MAX_MS 60000
// Sudut tutup/buka tutup tempat sampah dan rentang servo (derajat).
#define DWELL_SERVO_OPEN_DEG 90
#define DWELL_SERVO_CLOSE_DEG 0
#define DWELL_SERVO_RANGE_DEG 180
// Pin sinyal servo (lihat docs/08-wiring.md): GPIO23 -> Servo SIG.
#define DWELL_SERVO_PIN 23

// Menginisialisasi timer dan kanal LEDC servo tutup, lalu menutup tutup.
// @return ESP_OK jika berhasil.
esp_err_t dwell_init(void);

// Mengatur sudut servo tutup langsung, 0 sampai 180 derajat (lebar pulsa
// 500-2400 us). Nilai di-clamp ke rentang tersebut. Dipakai console demo dan
// dwell_run(); tidak memicu buka/tutup otomatis.
void dwell_set_lid_angle(int deg);

// @return sudut servo tutup yang sedang aktif (derajat, 0..180).
int dwell_get_lid_angle(void);

// Menyalin status hardware servo untuk diagnostik console: sudut aktif
// (derajat), duty PWM yang sedang ditulis, lebar pulsa yang dihasilkan (us),
// dan frekuensi timer LEDC (Hz). Setiap argumen boleh NULL.
void dwell_get_lid_status(int* deg, uint32_t* duty, uint32_t* pulse_us, uint32_t* freq);

// Menutup tutup tempat sampah (tutup harus tertutup saat robot masuk ERROR).
// Dapat dipanggil di luar dwell_run(), misalnya dari penanganan error Task Executor
// atau dari tugas lain.
void dwell_close_lid(void);

// Prosedur dwell pada node tujuan (memblokir):
// 1) buka tutup dengan servo, 2) jalankan timer dwell dan atur ulang
// selama sensor IR tangan di bukaan tempat sampah mendeteksi tangan,
// 3) tutup tutup kembali.
// Dipanggil dari Task Executor saat robot sedang berdiri di node.
void dwell_run(void);

#endif
