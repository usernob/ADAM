#ifndef SRC_MOTOR_H
#define SRC_MOTOR_H

#include "esp_err.h"
#include "graph.h"
#include <stdint.h>

// Pin driver motor L298N.
#define MOTOR_PIN_ENA 14 // PWM kecepatan roda kiri
#define MOTOR_PIN_IN1 27 // direction roda kiri 1
#define MOTOR_PIN_IN2 26 // direction roda kiri 2
#define MOTOR_PIN_ENB 32 // PWM kecepatan roda kanan
#define MOTOR_PIN_IN3 25 // direction roda kanan 1
#define MOTOR_PIN_IN4 33 // direction roda kanan 2

#define MOTOR_PWM_FREQ_HZ 1000
#define MOTOR_PWM_RESOLUTION 8 // Resolusi 8-bit (0 - 255).

// Duty PWM maksimum per roda (sesuai resolusi 8-bit).
#define MOTOR_SPEED_MAX 255

// Kalibrasi belokan yang dipakai motor_turn_to_heading(). Nilai awal sama
// dengan konstanta default di motor.c dan dapat diubah saat runtime untuk
// percobaan (misalnya dari console demo motor).
typedef struct {
    int turn_speed_90;       // duty PWM belok 90 derajat (0..255).
    int turn_speed_uturn;    // duty PWM putar balik 180 derajat (0..255).
    int turn_time_90_ms;     // durasi belok 90 derajat.
    int turn_time_uturn_ms;  // durasi putar balik 180 derajat.
    int turn_pre_settle_ms;  // jeda sebelum manuver.
    int turn_post_settle_ms; // jeda sesudah manuver.
    int node_approach_ms;    // tetap ikuti garis setelah node terdeteksi, sebelum berhenti (0 = langsung).
} motor_calibration_t;

// Menyalin kalibrasi yang sedang aktif ke `out`.
void motor_get_calibration(motor_calibration_t* out);

// Mengganti kalibrasi aktif. @return ESP_OK, atau ESP_ERR_INVALID_ARG jika
// `cal` NULL, duty di luar 0..MOTOR_SPEED_MAX, atau durasi negatif.
esp_err_t motor_set_calibration(const motor_calibration_t* cal);

// Mengembalikan kalibrasi aktif ke nilai default di motor.c.
void motor_reset_calibration(void);

// Menginisialisasi pin arah L298N dan kanal PWM, menghentikan kedua roda, dan
// mengatur arah hadap ke utara.
// @return ESP_OK jika berhasil.
esp_err_t motor_init(void);

// Mengatur kecepatan tiap roda.
// @param left kecepatan roda kiri, -255..255 (negatif = mundur).
// @param right kecepatan roda kanan, -255..255 (negatif = mundur).
void motor_set_speed(int left, int right);

// Berhenti segera (semua pin arah low + duty 0).
void motor_halt(void);

// @return arah hadap motor saat ini.
dir_t motor_get_heading(void);

// Memutar robot di tempat sampai menghadap arah tujuan.
// Pemanggilan ini memblokir: robot tetap di tempat selama berputar.
// @param target_dir arah hadap tujuan.
void motor_turn_to_heading(dir_t target_dir);

#endif
