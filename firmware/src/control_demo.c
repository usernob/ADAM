#ifdef ADAM_CONTROL_DEMO

#include "control_demo.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "dwell.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "line_follow.h"
#include "motor.h"
#include "node_detector.h"
#include "sensors.h"
#include "time_util.h"
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char* TAG = "control_demo";

#define DEMO_LINE_MAX 128
#define DEMO_SPEED_DEFAULT 160

// Gerakan maju/mundur dihentikan otomatis oleh timer satu kali, sehingga
// console tetap bisa menerima "stop" kapan saja.
static TimerHandle_t s_stop_timer;
static volatile TickType_t s_stop_tick; // 0 = tidak ada gerakan aktif.
static volatile bool s_turning;         // true saat motor_turn_to_heading() berjalan.
static int s_drive_speed = DEMO_SPEED_DEFAULT;

static volatile bool s_line_follow = false;      // true saat mode ikuti garis aktif.
static volatile bool s_line_task_running = false; // cegah dua task ikuti garis.
static int s_line_duration_ms = 0;                // 0 = sampai node atau 'stop'.

// Cetak pembacaan sensor (dipanggil dari perintah console 'sensor').
static void print_sensors(void) {
    int line[SENSORS_LINE_COUNT];
    sensors_read_line(line);

    const bool marker = sensors_is_color_marker_present();
    const float distance_cm = sensors_get_ultrasonic_distance_cm();
    const uint8_t trash = sensors_get_trash_level_percent();
    const bool hand = sensors_is_hand_detected();
    const uint8_t battery = sensors_get_battery_percent();

    ESP_LOGI(TAG, "Line[K,T,R]=%d%d%d | Marker=%s | US=%.1f cm | Trash=%u%% | Hand=%s | Battery=%u%%", line[0], line[1],
             line[2], marker ? "YA" : "TIDAK", distance_cm, (unsigned)trash, hand ? "YA" : "TIDAK", (unsigned)battery);
}

static void print_calibration(void) {
    motor_calibration_t cal;
    motor_get_calibration(&cal);
    ESP_LOGI(TAG, "Kalibrasi: s90=%d su=%d t90=%d tu=%d pre=%d post=%d approach=%d", cal.turn_speed_90,
             cal.turn_speed_uturn, cal.turn_time_90_ms, cal.turn_time_uturn_ms, cal.turn_pre_settle_ms,
             cal.turn_post_settle_ms, cal.node_approach_ms);
}

static void print_help(void) {
    ESP_LOGI(TAG, "Perintah (duty 0..%d, waktu dalam ms):", MOTOR_SPEED_MAX);
    ESP_LOGI(TAG, "  maju <ms> [duty] | mundur <ms> [duty]  - jalan, lalu auto-stop");
    ESP_LOGI(TAG, "  kiri | kanan | balik                  - belok relatif (memakai kalibrasi motor.c)");
    ESP_LOGI(TAG, "  ikut [durasi_ms]                      - ikuti garis, lalu belok kiri di node");
    ESP_LOGI(TAG, "  stop | status | heading | speed <duty> | io");
    ESP_LOGI(TAG, "  cal [s90|su|t90|tu|pre|post|approach] <nilai> | cal reset | cal");
    ESP_LOGI(TAG, "  servo [open|close|test|pin|<0-%d>]      - servo: open=%d, close=%d, test=sweep, pin=ukur pulsa",
             DWELL_SERVO_RANGE_DEG, DWELL_SERVO_OPEN_DEG, DWELL_SERVO_CLOSE_DEG);
    ESP_LOGI(TAG, "  sensor | sensor read                  - cetak satu baris pembacaan seluruh sensor");
    ESP_LOGI(TAG, "IO otomatis tampil tiap 100 ms saat motor jalan/belok (atau ketik 'io').");
    ESP_LOGI(TAG, "Contoh: maju 2000 255 | kanan | servo test | servo 45 | sensor");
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

// Mengikuti garis, lalu berhenti dan belok kiri 90 derajat saat node
// terdeteksi. Line follower dan deteksi node memakai modul bersama dengan
// executor (line_follow.h, node_detector.h). Jendela approach dari kalibrasi
// ikut dipakai sebelum robot berhenti.
static void line_follow_task(void* arg) {
    (void)arg;
    const int64_t stop_at = s_line_duration_ms > 0 ? now_ms() + s_line_duration_ms : 0;
    line_follower_t follower;
    line_follower_reset(&follower);
    node_detector_t detector;
    node_detector_reset(&detector);

    ESP_LOGI(TAG, "Mulai ikuti garis%s; berhenti & belok kiri saat node terdeteksi",
             s_line_duration_ms > 0 ? " (dengan batas waktu)" : "");

    while (s_line_follow) {
        int line[SENSORS_LINE_COUNT];
        sensors_read_line(line);
        if (!s_line_follow) {
            break;
        }
        const int pattern = line_pattern(line);
        const int64_t now = now_ms();

        motor_calibration_t cal;
        motor_get_calibration(&cal);

        // Garis hilang: beri kelonggaran selama jendela approach. Di ujung garis
        // bertanda (node), garis memang berhenti; kalau penanda tetap tidak
        // terbaca, ujung garis diperlakukan sebagai node agar demo tetap belok
        // kiri, bukan berhenti sebagai error.
        const int64_t limit_ms = line_lost_limit_ms(detector.approaching, cal.node_approach_ms);
        if (line_follower_line_lost(&follower, pattern != 0, now, limit_ms)) {
            motor_halt();
            ESP_LOGW(TAG, "Garis hilang: ujung garis dianggap node, belok kiri");
            do_turn("KIRI", -1);
            s_line_follow = false;
            break;
        }

        // PID line follower dari modul bersama.
        int left_duty;
        int right_duty;
        line_follower_step(&follower, line, &left_duty, &right_duty);
        motor_set_speed(left_duty, right_duty);

        // Deteksi node memakai modul bersama dengan executor; jadwal sampling
        // penanda juga diatur modul tersebut.
        if (node_detector_marker_due(&detector, now)) {
            node_detector_marker_sample(&detector, sensors_is_color_marker_present(), now);
        }
        const bool was_approaching = detector.approaching;
        const bool arrived = node_detector_update(&detector, pattern, now, cal.node_approach_ms);
        if (!was_approaching && detector.approaching) {
            ESP_LOGI(TAG, "Node terdeteksi: approach %d ms sebelum berhenti", cal.node_approach_ms);
        }

        if (arrived) {
            motor_halt();
            ESP_LOGI(TAG, "Node tercapai: belok kiri 90 derajat");
            do_turn("KIRI", -1);
            s_line_follow = false;
            break;
        }

        if (stop_at > 0 && now >= stop_at) {
            ESP_LOGI(TAG, "Batas waktu ikuti garis habis");
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(LINE_PID_LOOP_MS));
    }

    motor_halt();
    s_line_follow = false;
    s_line_task_running = false;
    ESP_LOGI(TAG, "Mode ikuti garis selesai, heading %s", STR_DIR[motor_get_heading()]);
    vTaskDelete(NULL);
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
        ESP_LOGE(TAG, "Format: cal <s90|su|t90|tu|pre|post|approach> <nilai> | cal reset");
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
    } else if (strcasecmp(field, "approach") == 0) {
        cal.node_approach_ms = number;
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

// Status servo: sudut, duty PWM, lebar pulsa, dan frekuensi timer. Duty yang
// dibaca adalah duty AKTIF di hardware (register duty_read), dan hardware hanya
// memuat nilai baru di akhir periode PWM (20 ms), jadi tunggu satu periode dulu
// supaya nilai dari perintah terbaru benar-benar terbaca.
static void print_servo_status(void) {
    vTaskDelay(pdMS_TO_TICKS(30));

    int deg;
    uint32_t duty;
    uint32_t pulse_us;
    uint32_t freq;
    dwell_get_lid_status(&deg, &duty, &pulse_us, &freq);
    ESP_LOGI(TAG, "Servo: %d derajat | duty=%lu (%lu us) | %lu Hz | open=%d close=%d", deg, (unsigned long)duty,
             (unsigned long)pulse_us, (unsigned long)freq, DWELL_SERVO_OPEN_DEG, DWELL_SERVO_CLOSE_DEG);
}

// Diagnostik pin: ukur pulsa HIGH pada GPIO23 selama 100 ms (sekitar 5 periode
// 50 Hz). Membuktikan sinyal benar-benar keluar dari chip beserta lebar pulsa
// dan frekuensinya, tanpa perlu osiloskop. Memblokir console 100 ms.
static void measure_servo_pin(void) {
    const int64_t t0 = esp_timer_get_time();
    int64_t rise_us = -1;
    int64_t first_rise_us = -1;
    int64_t last_rise_us = -1;
    int high_us = -1;
    int pulses = 0;

    while (esp_timer_get_time() - t0 < 100000) {
        const bool high = gpio_get_level((gpio_num_t)DWELL_SERVO_PIN) != 0;
        const int64_t now = esp_timer_get_time();

        if (high && rise_us < 0) {
            rise_us = now;
            if (first_rise_us < 0) {
                first_rise_us = now;
            }
            last_rise_us = now;
            pulses++;
        } else if (!high && rise_us >= 0) {
            if (high_us < 0) {
                high_us = (int)(now - rise_us);
            }
            rise_us = -1;
        }
    }

    if (pulses == 0 || high_us < 0) {
        ESP_LOGE(TAG, "GPIO%d: pulsa tidak terdeteksi (level %d) - sinyal servo tidak keluar dari chip",
                 DWELL_SERVO_PIN, gpio_get_level((gpio_num_t)DWELL_SERVO_PIN));
        return;
    }

    const int64_t span_us = last_rise_us - first_rise_us;
    int period_us = 0;
    int freq_hz = 0;
    if (pulses > 1 && span_us > 0) {
        period_us = (int)(span_us / (pulses - 1));
        freq_hz = period_us > 0 ? (int)(1000000 / period_us) : 0;
    }
    ESP_LOGI(TAG, "GPIO%d: %d pulsa | lebar HIGH %d us | periode %d us (%d Hz)", DWELL_SERVO_PIN, pulses, high_us,
             period_us, freq_hz);
}

// Servo test: sweep penuh 0 -> 180 -> 0 (10 derajat tiap 30 ms) lalu kembali
// ke posisi tutup. Memblokir console sekitar 1 detik.
static void servo_sweep(void) {
    ESP_LOGI(TAG, "Servo test: sweep 0 -> %d -> 0 derajat", DWELL_SERVO_RANGE_DEG);
    for (int deg = 0; deg <= DWELL_SERVO_RANGE_DEG; deg += 10) {
        dwell_set_lid_angle(deg);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    for (int deg = DWELL_SERVO_RANGE_DEG; deg >= 0; deg -= 10) {
        dwell_set_lid_angle(deg);
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    dwell_set_lid_angle(DWELL_SERVO_CLOSE_DEG);
    print_servo_status();
}

// Perintah servo tutup: 'servo' menampilkan status, 'servo open'/'servo close'
// memakai sudut dari dwell.h, 'servo <deg>' mengatur langsung, 'servo test'
// melakukan sweep penuh, dan 'servo pin' mengukur pulsa nyata di GPIO23.
// Nilai di-clamp ke rentang 0..DWELL_SERVO_RANGE_DEG.
static void handle_servo(const char* arg) {
    if (arg == NULL) {
        print_servo_status();
        return;
    }

    if (strcasecmp(arg, "open") == 0 || strcasecmp(arg, "buka") == 0) {
        dwell_set_lid_angle(DWELL_SERVO_OPEN_DEG);
    } else if (strcasecmp(arg, "close") == 0 || strcasecmp(arg, "tutup") == 0) {
        dwell_set_lid_angle(DWELL_SERVO_CLOSE_DEG);
    } else if (strcasecmp(arg, "test") == 0 || strcasecmp(arg, "sweep") == 0) {
        servo_sweep();
        return;
    } else if (strcasecmp(arg, "pin") == 0 || strcasecmp(arg, "scope") == 0 || strcasecmp(arg, "ukur") == 0) {
        // Status dulu (nilai yang diminta), lalu ukur pulsa nyata di pin.
        print_servo_status();
        measure_servo_pin();
        return;
    } else {
        int deg;
        if (!parse_int(arg, &deg) || deg < 0 || deg > DWELL_SERVO_RANGE_DEG) {
            ESP_LOGE(TAG, "Format: servo [open|close|test|pin|<0-%d>]", DWELL_SERVO_RANGE_DEG);
            return;
        }
        dwell_set_lid_angle(deg);
    }
    print_servo_status();
}

// Perintah sensor: membaca seluruh sensor lalu mencetak satu baris.
static void handle_sensor(const char* arg) {
    if (arg != NULL && strcasecmp(arg, "read") != 0 && strcasecmp(arg, "baca") != 0) {
        ESP_LOGE(TAG, "Format: sensor [read]");
        return;
    }
    print_sensors();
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
    const bool turn_cmd = strcasecmp(cmd, "kiri") == 0 || strcasecmp(cmd, "left") == 0 ||
                          strcasecmp(cmd, "kanan") == 0 || strcasecmp(cmd, "right") == 0 ||
                          strcasecmp(cmd, "balik") == 0 || strcasecmp(cmd, "uturn") == 0;

    // Selama mode ikuti garis, perintah gerak manual ditolak agar tidak berebut
    // kendali motor; 'stop' tetap bisa dipakai.
    if (s_line_follow && (forward || backward || turn_cmd)) {
        ESP_LOGW(TAG, "Mode ikuti garis aktif; ketik 'stop' dulu");
        return;
    }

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
    } else if (strcasecmp(cmd, "ikut") == 0 || strcasecmp(cmd, "garis") == 0 || strcasecmp(cmd, "line") == 0 ||
               strcasecmp(cmd, "follow") == 0) {
        int duration_ms = 0;
        if (arg1 != NULL && (!parse_int(arg1, &duration_ms) || duration_ms < 0)) {
            ESP_LOGE(TAG, "Format: ikut [durasi_ms]");
            return;
        }
        if (s_line_task_running) {
            ESP_LOGW(TAG, "Mode ikuti garis sudah berjalan");
            return;
        }
        s_line_duration_ms = duration_ms;
        s_line_follow = true;
        s_line_task_running = true;
        if (xTaskCreate(line_follow_task, "line_follow", 4096, NULL, 2, NULL) != pdTRUE) {
            s_line_follow = false;
            s_line_task_running = false;
            ESP_LOGE(TAG, "Gagal membuat task ikuti garis");
            return;
        }
    } else if (strcasecmp(cmd, "stop") == 0 || strcasecmp(cmd, "halt") == 0) {
        s_line_follow = false;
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
    } else if (strcasecmp(cmd, "servo") == 0) {
        handle_servo(arg1);
    } else if (strcasecmp(cmd, "sensor") == 0 || strcasecmp(cmd, "baca") == 0) {
        handle_sensor(arg1);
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

void control_demo_run(void) {
    ESP_ERROR_CHECK(motor_init());
    ESP_ERROR_CHECK(sensors_init());
    ESP_ERROR_CHECK(dwell_init()); // servo tutup pin 23, langsung tertutup saat boot.

    s_stop_timer = xTimerCreate("demo_stop", 1, pdFALSE, NULL, stop_timer_cb);
    if (s_stop_timer == NULL) {
        ESP_LOGE(TAG, "Gagal membuat timer auto-stop");
        return;
    }
    xTaskCreate(io_monitor_task, "io_monitor", 2048, NULL, 1, NULL);

    ESP_LOGI(TAG, "=== ADAM CONTROL DEMO INTERAKTIF ===");
    ESP_LOGI(TAG, "Motor diam dan servo tertutup saat startup. Ketik 'help' untuk daftar perintah.");
    ESP_LOGI(TAG, "Sensor dibaca dengan 'sensor', servo digerakkan dengan 'servo open|close|<derajat>'.");
    print_calibration();
    print_servo_status(); // duty saat boot membuktikan PWM servo sudah aktif.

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
