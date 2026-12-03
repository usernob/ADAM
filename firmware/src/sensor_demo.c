#if defined(ADAM_SENSOR_DEMO)

#include "sensor_demo.h"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "sensors.h"

static const char* TAG = "sensor_demo";

#define SENSOR_DEMO_INTERVAL_MS 500

void sensor_demo_run(void) {
    ESP_ERROR_CHECK(sensors_init());

    ESP_LOGI(TAG, "=== ADAM SENSOR DEMO ===");
    ESP_LOGI(TAG, "Mencetak nilai sensor tiap %d ms. Tekan Ctrl+C pada monitor untuk keluar.", SENSOR_DEMO_INTERVAL_MS);

    for (;;) {
        int line[SENSORS_LINE_COUNT];
        sensors_read_line(line);

        const bool marker = sensors_is_color_marker_present();
        const float distance_cm = sensors_get_ultrasonic_distance_cm();
        const uint8_t trash = sensors_get_trash_level_percent();
        const bool hand = sensors_is_hand_detected();
        const uint8_t battery = sensors_get_battery_percent();

        ESP_LOGI(TAG,
                 "Line[K,T,R]=%d%d%d | Marker=%s | US=%.1f cm | Trash=%u%% | Hand=%s | Battery=%u%%",
                 line[0], line[1], line[2], marker ? "YA" : "TIDAK", distance_cm, (unsigned)trash,
                 hand ? "YA" : "TIDAK", (unsigned)battery);

        vTaskDelay(pdMS_TO_TICKS(SENSOR_DEMO_INTERVAL_MS));
    }
}

#endif // ADAM_SENSOR_DEMO
