#if defined(ADAM_MOTOR_DEMO)

#include "motor_demo.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "motor.h"
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char* TAG = "motor_demo";

#define DEMO_LINE_MAX 128
#define DEMO_SPEED_DEFAULT 160

// Gerakan maju/mundur dihentikan otomatis oleh timer satu kali, sehingga
// console tetap bisa menerima "stop" kapan saja.
static TimerHandle_t s_stop_timer;
static volatile TickType_t s_stop_tick; // 0 = tidak ada gerakan aktif.
static volatile bool s_turning;         // true saat motor_turn_to_heading() berjalan.
static int s_drive_speed = DEMO_SPEED_DEFAULT;

static void print_calibration(void) {
    motor_calibration_t cal;
    motor_get_calibration(&cal);
    ESP_LOGI(TAG, "Kalibrasi: s90=%d su=%d t90=%d tu=%d pre=%d post=%d", cal.turn_speed_90, cal.turn_speed_uturn,
             cal.turn_time_90_ms, cal.turn_time_uturn_ms, cal.turn_pre_settle_ms, cal.turn_post_settle_ms);
}

static void print_help(void) {
    ESP_LOGI(TAG, "Perintah (duty 0..%d, waktu dalam ms):", MOTOR_SPEED_MAX);
    ESP_LOGI(TAG, "  maju <ms> [duty] | mundur <ms> [duty]  - jalan, lalu auto-stop");
    ESP_LOGI(TAG, "  kiri | kanan | balik                  - belok relatif (memakai kalibrasi motor.c)");
    ESP_LOGI(TAG, "  stop | status | heading | speed <duty> | io");
    ESP_LOGI(TAG, "  cal [s90|su|t90|tu|pre|post] <nilai> | cal reset | cal");
    ESP_LOGI(TAG, "IO otomatis tampil tiap 100 ms saat motor jalan/belok (atau ketik 'io').");
    ESP_LOGI(TAG, "Contoh: maju 2000 255 | kanan | cal tu 4000 | balik | cal");
    ESP_LOGI(TAG, "Catatan: 'balik' memakai durasi tu; jika t90 diubah, sesuaikan tu.");
}

static void stop_timer_cb(TimerHandle_t timer) {
    (void)timer;
    motor_halt();
    s_stop_tick = 0;
    ESP_LOGI(TAG, "Auto-stop: motor berhenti");
}

static void cancel_move(bool announce) {
    xTimerStop(s_stop_timer, 0);
    motor_halt();
    s_stop_tick = 0;
    if (announce) {
        ESP_LOGI(TAG, "STOP");
    }
}

static void drive_for(int speed, int duration_ms) {
    if (duration_ms <= 0) {
        cancel_move(true);
        return;
    }

    // Fail tick 100 Hz, durasi < 10 ms harus tetap dibulatkan ke 1 tick agar
    // perioda timer tidak pernah 0 (xTimerCreate/xTimerChangePeriod menolak 0).
    TickType_t ticks = pdMS_TO_TICKS(duration_ms);
    if (ticks == 0) {
        ticks = 1;
    }

    xTimerStop(s_stop_timer, 0);
    motor_set_speed(speed, speed);
    s_stop_tick = xTaskGetTickCount() + ticks;
    xTimerChangePeriod(s_stop_timer, ticks, 0);
    xTimerStart(s_stop_timer, 0);
    ESP_LOGI(TAG, "%s duty %d selama %d ms", speed >= 0 ? "MAJU" : "MUNDUR", abs(speed), duration_ms);
}

static bool parse_int(const char* text, int* out) {
    char* end = NULL;
    const long value = strtol(text, &end, 10);
    if (text == end || end == NULL || *end != '\0' || value < INT_MIN || value > INT_MAX) {
        return false;
    }
    *out = (int)value;
    return true;
}

static void handle_drive(const char* arg_ms, const char* arg_duty, bool forward) {
    int duration_ms;
    if (arg_ms == NULL || !parse_int(arg_ms, &duration_ms) || duration_ms < 0) {
        ESP_LOGE(TAG, "Format: %s <ms> [duty]", forward ? "maju" : "mundur");
        return;
    }

    int duty = s_drive_speed;
    if (arg_duty != NULL && !parse_int(arg_duty, &duty)) {
        ESP_LOGE(TAG, "Duty tidak valid");
        return;
    }
    if (duty < 0 || duty > MOTOR_SPEED_MAX) {
        ESP_LOGE(TAG, "Duty harus 0..%d", MOTOR_SPEED_MAX);
        return;
    }

    drive_for(forward ? duty : -duty, duration_ms);
}

// Belok relatif terhadap arah sekarang: -1 = kiri, +1 = kanan, +2 = balik.
// Tetap memakai motor_turn_to_heading() agar speed/durasi mengikuti motor.c.
static void do_turn(const char* name, int steps) {
    cancel_move(false);
    const dir_t from = motor_get_heading();
    const dir_t target = (dir_t)(((int)from + steps + 4) % 4);
    ESP_LOGI(TAG, "%s: %s -> %s (kalibrasi motor.c)", name, STR_DIR[from], STR_DIR[target]);
    s_turning = true;
    motor_turn_to_heading(target);
    s_turning = false;
    ESP_LOGI(TAG, "Heading sekarang: %s", STR_DIR[motor_get_heading()]);
}

// Diagnostik: baca balik level pin arah dan duty PWM yang sedang aktif.
static void print_io(void) {
    ESP_LOGI(TAG, "IO: IN1=%d IN2=%d IN3=%d IN4=%d | ENA=%lu ENB=%lu", gpio_get_level((gpio_num_t)MOTOR_PIN_IN1),
             gpio_get_level((gpio_num_t)MOTOR_PIN_IN2), gpio_get_level((gpio_num_t)MOTOR_PIN_IN3),
             gpio_get_level((gpio_num_t)MOTOR_PIN_IN4),
             (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0),
             (unsigned long)ledc_get_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1));
}

// Cetak IO otomatis selama maju/mundur atau belok, tanpa perlu mengetik 'io'.
static void io_monitor_task(void* arg) {
    (void)arg;
    for (;;) {
        if (s_stop_tick != 0 || s_turning) {
            print_io();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void handle_status(void) {
    int64_t remaining_ms = 0;
    if (s_stop_tick != 0) {
        const TickType_t left = s_stop_tick - xTaskGetTickCount();
        if (left > 0) {
            remaining_ms = (int64_t)left * portTICK_PERIOD_MS;
        }
    }
    const char* state = remaining_ms > 0 ? "JALAN" : "DIAM";
    ESP_LOGI(TAG, "Motor: %s, sisa %" PRId64 " ms, heading %s", state, remaining_ms,
             STR_DIR[motor_get_heading()]);
}

static void handle_cal(const char* field, const char* value) {
    if (field == NULL) {
        print_calibration();
        return;
    }
    if (strcasecmp(field, "reset") == 0) {
        motor_reset_calibration();
        print_calibration();
        return;
    }

    int number;
    if (value == NULL || !parse_int(value, &number)) {
        ESP_LOGE(TAG, "Format: cal <s90|su|t90|tu|pre|post> <nilai> | cal reset");
        return;
    }

    motor_calibration_t cal;
    motor_get_calibration(&cal);
    if (strcasecmp(field, "s90") == 0) {
        cal.turn_speed_90 = number;
    } else if (strcasecmp(field, "su") == 0) {
        cal.turn_speed_uturn = number;
    } else if (strcasecmp(field, "t90") == 0) {
        cal.turn_time_90_ms = number;
    } else if (strcasecmp(field, "tu") == 0) {
        cal.turn_time_uturn_ms = number;
    } else if (strcasecmp(field, "pre") == 0) {
        cal.turn_pre_settle_ms = number;
    } else if (strcasecmp(field, "post") == 0) {
        cal.turn_post_settle_ms = number;
    } else {
        ESP_LOGE(TAG, "Field kalibrasi tidak dikenal: %s", field);
        return;
    }

    if (motor_set_calibration(&cal) != ESP_OK) {
        ESP_LOGE(TAG, "Nilai tidak valid (duty 0..%d, waktu >= 0)", MOTOR_SPEED_MAX);
        return;
    }
    print_calibration();
}

static void handle_line(char* line) {
    char* cmd = strtok(line, " \t");
    if (cmd == NULL) {
        return;
    }
    char* arg1 = strtok(NULL, " \t");
    char* arg2 = strtok(NULL, " \t");

    const bool forward = strcasecmp(cmd, "maju") == 0 || strcasecmp(cmd, "forward") == 0 || strcasecmp(cmd, "f") == 0;
    const bool backward =
        strcasecmp(cmd, "mundur") == 0 || strcasecmp(cmd, "backward") == 0 || strcasecmp(cmd, "b") == 0;

    if (strcasecmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        print_help();
    } else if (forward || backward) {
        handle_drive(arg1, arg2, forward);
    } else if (strcasecmp(cmd, "kiri") == 0 || strcasecmp(cmd, "left") == 0) {
        do_turn("KIRI", -1);
    } else if (strcasecmp(cmd, "kanan") == 0 || strcasecmp(cmd, "right") == 0) {
        do_turn("KANAN", 1);
    } else if (strcasecmp(cmd, "balik") == 0 || strcasecmp(cmd, "uturn") == 0) {
        do_turn("BALIK", 2);
    } else if (strcasecmp(cmd, "stop") == 0 || strcasecmp(cmd, "halt") == 0) {
        cancel_move(true);
    } else if (strcasecmp(cmd, "status") == 0) {
        handle_status();
    } else if (strcasecmp(cmd, "io") == 0) {
        print_io();
    } else if (strcasecmp(cmd, "heading") == 0) {
        ESP_LOGI(TAG, "Heading: %s", STR_DIR[motor_get_heading()]);
    } else if (strcasecmp(cmd, "speed") == 0) {
        int duty;
        if (arg1 == NULL || !parse_int(arg1, &duty) || duty < 0 || duty > MOTOR_SPEED_MAX) {
            ESP_LOGE(TAG, "Format: speed <0..%d>", MOTOR_SPEED_MAX);
            return;
        }
        s_drive_speed = duty;
        ESP_LOGI(TAG, "Duty default untuk maju/mundur: %d", s_drive_speed);
    } else if (strcasecmp(cmd, "cal") == 0 || strcasecmp(cmd, "calib") == 0 || strcasecmp(cmd, "kalibrasi") == 0) {
        handle_cal(arg1, arg2);
    } else {
        ESP_LOGE(TAG, "Perintah tidak dikenal: %s (ketik 'help')", cmd);
    }
}

// Console UART default memakai VFS non-blocking: getchar() mengembalikan EOF
// saat belum ada data. EOF jangan dianggap akhir baris - tunggu dengan jeda
// 1 tick sampai benar-benar ada CR/LF. Newlib sudah mengubah CR jadi LF
// sesuai sdkconfig, jadi CR, LF, dan CRLF semuanya diterima.
static bool read_line(char* buffer, size_t size) {
    size_t len = 0;
    while (len + 1 < size) {
        const int ch = getchar();
        if (ch == EOF) {
            vTaskDelay(1);
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && len == 0) {
                continue; // LF kedua dari pasangan CRLF / baris kosong.
            }
            break;
        }
        if (ch == '\b' || ch == 0x7f) {
            if (len > 0) {
                len--;
            }
            continue;
        }
        buffer[len++] = (char)ch;
    }
    buffer[len] = '\0';
    return len > 0;
}

void motor_demo_run(void) {
    ESP_ERROR_CHECK(motor_init());

    s_stop_timer = xTimerCreate("demo_stop", 1, pdFALSE, NULL, stop_timer_cb);
    if (s_stop_timer == NULL) {
        ESP_LOGE(TAG, "Gagal membuat timer auto-stop");
        return;
    }
    xTaskCreate(io_monitor_task, "io_monitor", 2048, NULL, 1, NULL);

    ESP_LOGI(TAG, "=== ADAM MOTOR DEMO INTERAKTIF ===");
    ESP_LOGI(TAG, "Motor diam saat startup. Ketik 'help' untuk daftar perintah.");
    print_calibration();

    char line[DEMO_LINE_MAX];
    for (;;) {
        printf("adam> ");
        (void)fflush(stdout);
        if (!read_line(line, sizeof(line))) {
            continue;
        }
        ESP_LOGI(TAG, "> %s", line);
        handle_line(line);
    }
}

#endif
