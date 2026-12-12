#include "motor.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "graph.h"
#include "hal/gpio_types.h"
#include "hal/ledc_types.h"
#include "soc/clk_tree_defs.h"
#include "soc/gpio_num.h"
#include <stddef.h>
#include <stdint.h>

static const char* TAG = "motor";

// arah hadap internal robot: selalu utara saat boot dan hanya berubah
// melalui motor_turn_to_heading().
static volatile dir_t s_heading = DIR_NORTH;

// Kalibrasi belokan: kecepatan dan durasi belokan 90 derajat, belokan 180
// derajat, serta waktu stabilisasi sebelum dan sesudah manuver.
#define TURN_SPEED_90 180
#define TURN_SPEED_UTURN 185
#define TURN_TIME_90_MS 1100
#define TURN_TIME_UTURN_MS 1900
#define TURN_PRE_SETTLE_MS 150
#define TURN_POST_SETTLE_MS 150
// Jeda tetap mengikuti garis setelah node terdeteksi, sebelum robot berhenti
// dan berbelok. 0 = langsung berhenti seperti sebelumnya.
#define NODE_APPROACH_MS 500

// Kalibrasi aktif: defaultnya mengikuti konstanta di atas, tetapi bisa diubah
// saat runtime lewat motor_set_calibration() tanpa mengubah source.
static motor_calibration_t s_cal = {
    .turn_speed_90 = TURN_SPEED_90,
    .turn_speed_uturn = TURN_SPEED_UTURN,
    .turn_time_90_ms = TURN_TIME_90_MS,
    .turn_time_uturn_ms = TURN_TIME_UTURN_MS,
    .turn_pre_settle_ms = TURN_PRE_SETTLE_MS,
    .turn_post_settle_ms = TURN_POST_SETTLE_MS,
    .node_approach_ms = NODE_APPROACH_MS,
};

// Kanal LEDC motor (satu timer bersama, 1 kHz, 8-bit).
#define MOTOR_LEDC_TIMER LEDC_TIMER_0
#define MOTOR_LEDC_CH_LEFT LEDC_CHANNEL_0
#define MOTOR_LEDC_CH_RIGHT LEDC_CHANNEL_1

// Menulis level logika pada pin output motor.
static void pin_write(int pin, int level) {
    gpio_set_level((gpio_num_t)pin, level);
}

// Menggerakkan satu roda: atur pin arah dari tanda kecepatan, lalu duty PWM.
static void motor_drive(int in1, int in2, ledc_channel_t channel, int speed) {
    if (speed >= 0) {
        pin_write(in1, 1);
        pin_write(in2, 0);
    } else {
        pin_write(in1, 0);
        pin_write(in2, 1);
        speed = -speed;
    }

    ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, (uint32_t)speed);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

esp_err_t motor_init(void) {
    // Pin arah L298N.
    const gpio_config_t dir_cfg = {
        .pin_bit_mask =
            (1ULL << MOTOR_PIN_IN1) | (1ULL << MOTOR_PIN_IN2) | (1ULL << MOTOR_PIN_IN3) | (1ULL << MOTOR_PIN_IN4),
        .mode = GPIO_MODE_INPUT_OUTPUT, // input ikut aktif agar gpio_get_level() bisa dipakai untuk diagnostik
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&dir_cfg), TAG, "Motor GPIO failed");

    // Kanal PWM ENA/ENB dari satu timer (1 kHz, 8-bit).
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = MOTOR_LEDC_TIMER,
        .duty_resolution = MOTOR_PWM_RESOLUTION,
        .freq_hz = MOTOR_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "LEDC timer failed");

    const ledc_channel_config_t channels[] = {
        {
            .gpio_num = MOTOR_PIN_ENA,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = MOTOR_LEDC_CH_LEFT,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = MOTOR_LEDC_TIMER,
            .duty = 0,
            .hpoint = 0,
        },
        {
            .gpio_num = MOTOR_PIN_ENB,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = MOTOR_LEDC_CH_RIGHT,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = MOTOR_LEDC_TIMER,
            .duty = 0,
            .hpoint = 0,
        },
    };
    for (size_t i = 0; i < 2; i++) {
        ESP_RETURN_ON_ERROR(ledc_channel_config(&channels[i]), TAG, "LEDC channel %d failed", (int)i);
    }

    motor_halt();
    s_heading = DIR_NORTH;

    ESP_LOGI(TAG, "L298N ready (PWM %d Hz, %d-bit), heading %s", MOTOR_PWM_FREQ_HZ, MOTOR_PWM_RESOLUTION,
             STR_DIR[s_heading]);
    return ESP_OK;
}

void motor_set_speed(int left, int right) {
    // Batasi ke rentang duty 8-bit; tanda menentukan arah.
    if (left > MOTOR_SPEED_MAX) {
        left = MOTOR_SPEED_MAX;
    }
    if (left < -MOTOR_SPEED_MAX) {
        left = -MOTOR_SPEED_MAX;
    }
    if (right > MOTOR_SPEED_MAX) {
        right = MOTOR_SPEED_MAX;
    }
    if (right < -MOTOR_SPEED_MAX) {
        right = -MOTOR_SPEED_MAX;
    }

    motor_drive(MOTOR_PIN_IN1, MOTOR_PIN_IN2, MOTOR_LEDC_CH_LEFT, left);
    motor_drive(MOTOR_PIN_IN3, MOTOR_PIN_IN4, MOTOR_LEDC_CH_RIGHT, right);
}

void motor_halt(void) {
    pin_write(MOTOR_PIN_IN1, 0);
    pin_write(MOTOR_PIN_IN2, 0);
    pin_write(MOTOR_PIN_IN3, 0);
    pin_write(MOTOR_PIN_IN4, 0);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CH_LEFT, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CH_LEFT);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CH_RIGHT, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CH_RIGHT);
}

dir_t motor_get_heading(void) {
    return s_heading;
}

void motor_get_calibration(motor_calibration_t* out) {
    if (out != NULL) {
        *out = s_cal;
    }
}

esp_err_t motor_set_calibration(const motor_calibration_t* cal) {
    if (cal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cal->turn_speed_90 < 0 || cal->turn_speed_90 > MOTOR_SPEED_MAX ||
        cal->turn_speed_uturn < 0 || cal->turn_speed_uturn > MOTOR_SPEED_MAX ||
        cal->turn_time_90_ms < 0 || cal->turn_time_uturn_ms < 0 ||
        cal->turn_pre_settle_ms < 0 || cal->turn_post_settle_ms < 0 || cal->node_approach_ms < 0) {
        return ESP_ERR_INVALID_ARG;
    }

    s_cal = *cal;
    return ESP_OK;
}

void motor_reset_calibration(void) {
    const motor_calibration_t defaults = {
        .turn_speed_90 = TURN_SPEED_90,
        .turn_speed_uturn = TURN_SPEED_UTURN,
        .turn_time_90_ms = TURN_TIME_90_MS,
        .turn_time_uturn_ms = TURN_TIME_UTURN_MS,
        .turn_pre_settle_ms = TURN_PRE_SETTLE_MS,
        .turn_post_settle_ms = TURN_POST_SETTLE_MS,
        .node_approach_ms = NODE_APPROACH_MS,
    };
    s_cal = defaults;
}

void motor_turn_to_heading(dir_t target_dir) {
    dir_t target = (dir_t)(target_dir & 0x03);

    // Selisih arah = (arah tujuan - arah saat ini) mod 4.
    int delta = (target - s_heading + 4) % 4;
    if (delta == 0) {
        return; // arah sudah sesuai; robot tetap lurus.
    }

    motor_halt();
    vTaskDelay(pdMS_TO_TICKS(s_cal.turn_pre_settle_ms));

    if (delta == 1) {
        // Belok kanan 90 derajat (arah baru = (arah saat ini + 1) mod 4)
        motor_set_speed(s_cal.turn_speed_90, -s_cal.turn_speed_90);
        vTaskDelay(pdMS_TO_TICKS(s_cal.turn_time_90_ms));
    } else if (delta == 2) {
        // Balik arah 180 derajat (putar balik)
        motor_set_speed(s_cal.turn_speed_uturn, -s_cal.turn_speed_uturn);
        vTaskDelay(pdMS_TO_TICKS(s_cal.turn_time_uturn_ms));
    } else {
        // Belok kiri 90 derajat (selisih 3)
        motor_set_speed(-s_cal.turn_speed_90, s_cal.turn_speed_90);
        vTaskDelay(pdMS_TO_TICKS(s_cal.turn_time_90_ms));
    }

    motor_halt();
    vTaskDelay(pdMS_TO_TICKS(s_cal.turn_post_settle_ms));
    s_heading = target;
}
