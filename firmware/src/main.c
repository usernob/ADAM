#include "dwell.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "executor.h"
#include "graph_fetch.h"
#include "motor.h"
#include "mqtt.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "path_resolver.h"
#include "sensors.h"
#include "wifi.h"
#include <inttypes.h>

static const char* TAG = "main";

#if defined(ADAM_MOTOR_DEMO)
// Mode demo motor: console interaktif lewat serial, tanpa WiFi/MQTT/sensor/
// navigasi. Logika demo ada di motor_demo.c supaya main.c tetap ringkas.
#    include "motor_demo.h"

void app_main(void) {
    motor_demo_run();
}

#elif defined(ADAM_SENSOR_DEMO)
// Mode demo sensor: mencetak pembacaan sensor ke serial, tanpa WiFi/MQTT/
// motor/navigasi. Logika demo ada di sensor_demo.c.
#    include "sensor_demo.h"

void app_main(void) {
    sensor_demo_run();
}

#else
// Mode normal: aplikasi penuh (MQTT, Dijkstra, sensor, dwell)

// Titik masuk aplikasi normal
void app_main(void) {
    ESP_LOGI(TAG, "Startup...");
    ESP_LOGI(TAG, "Free memory: %" PRIu32 " bytes", esp_get_free_heap_size());
    ESP_LOGI(TAG, "IDF version: %s", esp_get_idf_version());

    // Inisialisasi NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Inisialisasi stack jaringan global
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // Saat boot, robot berada di node 'A' menghadap utara dengan status IDLE: motor
    // dimulai menghadap utara, Route Finder dimulai di node 0, dan executor dimulai IDLE.
    // Lapisan perangkat keras diinisialisasi terlebih dahulu (motor, sensor, servo), lalu Task Executor.
    ESP_ERROR_CHECK(motor_init());
    ESP_ERROR_CHECK(sensors_init());
    ESP_ERROR_CHECK(dwell_init());

    ESP_ERROR_CHECK_WITHOUT_ABORT(wifi_init_sta());

    // graf diunduh dari server (GET /graph.bin, https). Task Fetch dimulai di sini;
    // MQTT menunggu hingga selesai di mqtt_app_start().
    ESP_ERROR_CHECK(graph_fetch_init());

    // Konsumen diinisialisasi sebelum produsen: handler koneksi MQTT mempublikasikan
    // snapshot telemetri sebelum online = 1, sehingga executor harus siap sebelum klien
    // dapat terhubung. Route Finder menunggu kotak surat siap.
    ESP_ERROR_CHECK(path_resolver_init());
    ESP_ERROR_CHECK(executor_init());

    ESP_ERROR_CHECK(mqtt_app_start());
}
#endif
