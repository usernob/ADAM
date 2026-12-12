#ifndef SRC_LINE_FOLLOW_H
#define SRC_LINE_FOLLOW_H

#include "sensors.h"
#include <stdbool.h>
#include <stdint.h>

// Konstanta PID line follower yang dipakai bersama oleh executor dan demo.
// Kecepatan dasar 160, Kp 45, Kd 18, loop kontrol 100 Hz.
#define LINE_PID_BASE_SPEED 160
#define LINE_PID_KP 45.0f
#define LINE_PID_KD 18.0f
#define LINE_PID_LOOP_MS 10

// Batas waktu garis hilang saat MOVING (ms).
#define LINE_LOST_MS 500

// State line follower: error PID sebelumnya dan waktu garis mulai hilang.
typedef struct {
    float last_error;
    int64_t lost_since_ms;
} line_follower_t;

// Reset state sebelum lintasan baru dimulai.
void line_follower_reset(line_follower_t* follower);

// Ringkasan pola dari sensors_read_line().
// @return mask 3-bit (bit0 = kiri, bit1 = tengah, bit2 = kanan).
int line_pattern(const int line[SENSORS_LINE_COUNT]);

// Satu langkah kontrol PID diferensial.
// @param left_duty diisi duty roda kiri.
// @param right_duty diisi duty roda kanan.
void line_follower_step(line_follower_t* follower, const int line[SENSORS_LINE_COUNT], int* left_duty,
                        int* right_duty);

// Perbarui pelacak garis hilang.
// @return true jika garis sudah hilang melewati limit_ms.
bool line_follower_line_lost(line_follower_t* follower, bool line_present, int64_t now, int64_t limit_ms);

// Batas LINE_LOST efektif. Jendela approach menambah kelonggaran agar approach
// tidak berubah menjadi error garis hilang.
static inline int64_t line_lost_limit_ms(bool approaching, int approach_ms) {
    return LINE_LOST_MS + (approaching ? approach_ms : 0);
}

#endif
