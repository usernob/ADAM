#include "sensors.h"

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/projdefs.h"
#include "freertos/task.h"
#include "hal/adc_types.h"
#include "hal/gpio_types.h"
#include "soc/gpio_num.h"
#include <stddef.h>
#include <stdint.h>

static const char* TAG = "sensors";

// Mock dipilih oleh flag build -DADAM_SENSOR_MOCK (platformio.ini:
// env debug / debug-sensor-mock). Build rilis bawaan membaca sensor nyata.
#ifndef ADAM_SENSOR_MOCK

// Aturan pembacaan TCS3200: penanda terang menghasilkan pulsa pendek (LOW < 150 us
// dengan skala 20%) sedangkan garis hitam menghasilkan pulsa panjang.
#    define TCS_BRIGHT_PULSE_US 150
// Batas pengukuran per kanal. Penanda hanya dikenali jika pulsa < 150 us, jadi
// tidak perlu menunggu 20 ms penuh: 2 ms sudah cukup untuk memastikan pulsa
// bukan penanda, sekaligus memangkas waktu blokir loop PID dari ~60 ms menjadi
// maksimal ~6 ms per pembacaan tiga kanal.
#    define TCS_PULSE_TIMEOUT_US 2000
// Jarak maksimum HC-SR04, juga digunakan sebagai nilai timeout (cm).
#    define SENSORS_US_TIMEOUT_CM 400.0f
// Jarak minimum HC-SR04 yang dapat dibaca (cm).
#    define SENSORS_US_MIN_CM 2.0f
// Kecepatan suara 0,0343 cm/us (jarak dibagi dua, pergi dan kembali).
#    define SENSORS_US_CM_PER_US 0.0343f
// Skala pembagi tegangan baterai ADC1_CH0 (GPIO36), 0-4095.
#    define SENSORS_ADC_MAX 4095

static adc_oneshot_unit_handle_t s_battery_adc = NULL;

// Memilih filter warna TCS3200 (S2/S3) sebelum mengukur.
static esp_err_t tcs_set_channel(int s2, int s3) {
    ESP_RETURN_ON_ERROR(gpio_set_level((gpio_num_t)SENSORS_PIN_TCS_S2, s2), TAG, "S2 write failed");
    ESP_RETURN_ON_ERROR(gpio_set_level((gpio_num_t)SENSORS_PIN_TCS_S3, s3), TAG, "S3 write failed");
    // Beri waktu filter internal TCS3200 stabil sebelum gerbang pengukuran.
    esp_rom_delay_us(500);
    return ESP_OK;
}

// Lebar pulsa LOW (us) pada TCS_OUT, setara pulseIn(pin, LOW, timeout).
// Polling setiap 1 us dengan esp_timer (dipanggil berkala oleh executor untuk
// mengambil sampel penanda warna node).
static uint32_t tcs_measure_pulse_low_us(void) {
    const int64_t deadline = TCS_PULSE_TIMEOUT_US;
    int64_t start;

    // Tunggu pin menjadi HIGH terlebih dahulu agar pengukuran dimulai pada tepi turun.
    start = esp_timer_get_time();
    while (!gpio_get_level((gpio_num_t)SENSORS_PIN_TCS_OUT)) {
        if (esp_timer_get_time() - start > deadline) {
            return deadline; // Tidak ada pulsa yang selesai.
        }
    }
    // Tunggu tepi turun (awal pulsa LOW).
    start = esp_timer_get_time();
    while (gpio_get_level((gpio_num_t)SENSORS_PIN_TCS_OUT)) {
        if (esp_timer_get_time() - start > deadline) {
            return deadline;
        }
    }
    start = esp_timer_get_time();
    // Tunggu tepi naik (akhir pulsa LOW).
    while (!gpio_get_level((gpio_num_t)SENSORS_PIN_TCS_OUT)) {
        if (esp_timer_get_time() - start > deadline) {
            return deadline; // Pulsa panjang menandakan permukaan gelap.
        }
    }
    return (uint32_t)(esp_timer_get_time() - start);
}

esp_err_t sensors_init(void) {
    // Kanal garis BFD-1000 (kiri=35, tengah=34, kanan=39) + IR tangan, echo HC-SR04, dan output TCS3200 sebagai input.
    const gpio_config_t input_cfg = {
        .pin_bit_mask = (1ULL << SENSORS_PIN_LF_LEFT) | (1ULL << SENSORS_PIN_LF_MIDDLE) |
                        (1ULL << SENSORS_PIN_LF_RIGHT) | (1ULL << SENSORS_PIN_HAND_IR) | (1ULL << SENSORS_PIN_US_ECHO) |
                        (1ULL << SENSORS_PIN_TCS_OUT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&input_cfg), TAG, "Input GPIO failed");

    const gpio_config_t output_cfg = {
        .pin_bit_mask = (1ULL << SENSORS_PIN_TCS_S0) | (1ULL << SENSORS_PIN_TCS_S1) | (1ULL << SENSORS_PIN_TCS_S2) |
                        (1ULL << SENSORS_PIN_TCS_S3) | (1ULL << SENSORS_PIN_US_TRIG) | (1ULL << SENSORS_PIN_BUZZER),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&output_cfg), TAG, "Output GPIO failed");

    // Skala keluaran TCS3200 20% (S0=HIGH, S1=LOW).
    gpio_set_level((gpio_num_t)SENSORS_PIN_TCS_S0, 1);
    gpio_set_level((gpio_num_t)SENSORS_PIN_TCS_S1, 0);
    ESP_ERROR_CHECK(tcs_set_channel(0, 0));

    // Pembagi tegangan battery pada ADC1_CH0 (GPIO36).
    const adc_oneshot_unit_init_cfg_t adc_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&adc_cfg, &s_battery_adc), TAG, "ADC unit failed");
    const adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_battery_adc, ADC_CHANNEL_0, &chan_cfg), TAG, "ADC channel failed");

    gpio_set_level((gpio_num_t)SENSORS_PIN_BUZZER, 0);
    gpio_set_level((gpio_num_t)SENSORS_PIN_US_TRIG, 0);

    ESP_LOGI(TAG, "Sensors ready: BFD-1000 3x IR, hand IR, TCS3200, HC-SR04, buzzer");
    return ESP_OK;
}

void sensors_read_line(int line[SENSORS_LINE_COUNT]) {
    // Urutan: line[0]=kiri (GPIO35/S_LEFT), line[1]=tengah (GPIO34/S_MIDDLE), line[2]=kanan (GPIO39/S_RIGHT).
    static const gpio_num_t pins[SENSORS_LINE_COUNT] = {
        (gpio_num_t)SENSORS_PIN_LF_LEFT,
        (gpio_num_t)SENSORS_PIN_LF_MIDDLE,
        (gpio_num_t)SENSORS_PIN_LF_RIGHT,
    };

    for (int i = 0; i < SENSORS_LINE_COUNT; i++) {
        int level = gpio_get_level(pins[i]);
#    if SENSORS_LINE_ACTIVE_LOW
        line[i] = (level == 0) ? 1 : 0;
#    else
        line[i] = (level != 0) ? 1 : 0;
#    endif
    }
}

// Mendeteksi penanda warna pada node. Merah = S2 low/S3 low,
// Hijau = S2 high/S3 high, Biru = S2 low/S3 high.
bool sensors_is_color_marker_present(void) {
    uint32_t r;
    uint32_t g;
    uint32_t b;

    if (tcs_set_channel(0, 0) != ESP_OK) {
        return false;
    }
    r = tcs_measure_pulse_low_us();

    if (tcs_set_channel(1, 1) != ESP_OK) {
        return false;
    }
    g = tcs_measure_pulse_low_us();

    if (tcs_set_channel(0, 1) != ESP_OK) {
        return false;
    }
    b = tcs_measure_pulse_low_us();

    // Semua kanal timeout (pulsa lebih panjang dari 20 ms) = tidak ada sinyal sama sekali.
    bool any_signal = (r < TCS_PULSE_TIMEOUT_US) || (g < TCS_PULSE_TIMEOUT_US) || (b < TCS_PULSE_TIMEOUT_US);
    if (!any_signal) {
        return false;
    }

    // Penanda terang: salah satu kanal menghasilkan pulsa pendek (< 150 us).
    return (r < TCS_BRIGHT_PULSE_US) || (g < TCS_BRIGHT_PULSE_US) || (b < TCS_BRIGHT_PULSE_US);
}

float sensors_get_ultrasonic_distance_cm(void) {
    // Pulsa pemicu 10 us (HC-SR04).
    gpio_set_level((gpio_num_t)SENSORS_PIN_US_TRIG, 0);
    esp_rom_delay_us(2);
    gpio_set_level((gpio_num_t)SENSORS_PIN_US_TRIG, 1);
    esp_rom_delay_us(10);
    gpio_set_level((gpio_num_t)SENSORS_PIN_US_TRIG, 0);

    // Tunggu echo naik (paling lama 10 ms).
    int64_t start = esp_timer_get_time();
    int64_t rise_time = -1;
    while (esp_timer_get_time() - start < 10000) {
        if (gpio_get_level((gpio_num_t)SENSORS_PIN_US_ECHO)) {
            rise_time = esp_timer_get_time();
            break;
        }
        esp_rom_delay_us(10);
    }
    if (rise_time < 0) {
        return SENSORS_US_TIMEOUT_CM;
    }

    // Tunggu echo turun (paling lama 25 ms ~ 4 m).
    while (gpio_get_level((gpio_num_t)SENSORS_PIN_US_ECHO)) {
        if (esp_timer_get_time() - rise_time > 25000) {
            return SENSORS_US_TIMEOUT_CM;
        }
    }

    // Kecepatan suara 0,0343 cm/us, jarak dibagi dua karena perjalanan bolak-balik.
    float cm = (float)(esp_timer_get_time() - rise_time) * SENSORS_US_CM_PER_US / 2.0f;
    if (cm < SENSORS_US_MIN_CM) {
        cm = SENSORS_US_MIN_CM;
    }
    if (cm > SENSORS_US_TIMEOUT_CM) {
        cm = SENSORS_US_TIMEOUT_CM;
    }
    return cm;
}

uint8_t sensors_get_trash_level_percent(void) {
    float cm = sensors_get_ultrasonic_distance_cm();
    float span = SENSORS_TRASH_EMPTY_CM - SENSORS_TRASH_FULL_CM;
    if (span <= 0.0f) {
        return 0;
    }

    float level = (SENSORS_TRASH_EMPTY_CM - cm) / span * 100.0f;
    if (level < 0.0f) {
        return 0;
    }
    if (level > 100.0f) {
        return 100;
    }
    return (uint8_t)(level + 0.5f);
}

bool sensors_is_hand_detected(void) {
    // Output sensor tangan FC-51: LOW = tangan/objek terdeteksi.
    return gpio_get_level((gpio_num_t)SENSORS_PIN_HAND_IR) == 0;
}

uint8_t sensors_get_battery_percent(void) {
    int raw = 0;
    if (s_battery_adc == NULL || adc_oneshot_read(s_battery_adc, ADC_CHANNEL_0, &raw) != ESP_OK) {
        return 0;
    }
    if (raw < 0) {
        raw = 0;
    }
    if (raw > SENSORS_ADC_MAX) {
        raw = SENSORS_ADC_MAX;
    }
    return (uint8_t)((raw * 100) / SENSORS_ADC_MAX);
}

void sensors_beep(int ms) {
    gpio_set_level((gpio_num_t)SENSORS_PIN_BUZZER, 1);
    vTaskDelay(pdMS_TO_TICKS(ms));
    gpio_set_level((gpio_num_t)SENSORS_PIN_BUZZER, 0);
}

#else

// Mock sensor (ADAM_SENSOR_MOCK): menjalankan seluruh firmware tanpa perangkat keras.
// Satu tugas memajukan skenario ter skrip dan setiap pemanggilan sensors_* membaca
// status yang dihasilkan, sehingga executor, loop dwell, dan telemetri MQTT melihat
// dunia yang konsisten:
//  - sensor garis: digerakkan oleh graf yang sebenarnya. Saat executor MOVING, mock mencari
//    edge yang sedang dilalui pada matriks terpasang:
//      - edge tidak ada (bobot 0) atau tidak ada graph -> tidak ada garis sama sekali,
//        sehingga executor memicu LINE_LOST seperti robot keluar lintasan;
//      - edge valid -> garis lurus {0,1,0} selama bobot * MOCK_TICKS_PER_WEIGHT
//        tick, lalu jendela node selama MOCK_NODE_TICKS tick (weight adalah jarak
//        relatif terhadap graf, 1..63).
//    Di dalam jendela node, pola mencerminkan topologi graf pada node kedatangan,
//    relatif terhadap arah masuk: tengah selalu menyala, ditambah sensor kanan untuk
//    cabang +90 derajat dan sensor kiri untuk -90 derajat (edge masuk di belakang
//    tidak digambar). node lurus atau jalan buntu tetap {0,1,0}.
//    Penanda warna hanya menyala di dalam jendela node yang sama - ini adalah
//    penanda node, sehingga interval edge melaporkan false.
//  - IR tangan: 5 s "tangan ada", 5 s menjauh, sehingga timer dwell diperpanjang.
//  - trash: +1 % setiap 5 s dari 40 %, mencapai ambang penuh dalam ~5 menit
//    (menguji parkir otomatis dan gerbang TRASH_FULL/bin_full).
//  - battery: -1 % setiap 30 s dari 100 %.
// Waktu/nilai dibuat sebagai makro agar pengujian dapat dipercepat atau diperlambat.
#    include "executor.h"
#    include "graph.h"

#    define MOCK_TICK_MS 100
#    define MOCK_TICKS_PER_WEIGHT 4   // 4 x 100 ms per satuan bobot (63 -> 25,2 s).
#    define MOCK_NODE_TICKS 6         // Jendela node 600 ms: cukup untuk 2 sampel penanda berjarak 100 ms.
#    define MOCK_HAND_PERIOD_TICKS 50 // 5 s tangan ada, lalu 5 s menjauh.
#    define MOCK_TRASH_START_PERCENT 40
#    define MOCK_TRASH_STEP_TICKS 50 // +1% setiap 5 s.
#    define MOCK_BATTERY_START_PERCENT 100
#    define MOCK_BATTERY_STEP_TICKS 300 // -1% setiap 30 s.

typedef struct {
    int line[SENSORS_LINE_COUNT];
    uint8_t battery;
    uint8_t trash_level;
    bool hand_detected;
    bool color_detected;
} sensor_mock_state_t;

static sensor_mock_state_t s_mock_state = {
    .line = {0, 1, 0},
    .battery = MOCK_BATTERY_START_PERCENT,
    .trash_level = MOCK_TRASH_START_PERCENT,
    .hand_detected = false,
    .color_detected = false,
};

static void sensor_mock_task(void* pvParameters) {
    TickType_t last = xTaskGetTickCount();
    uint32_t ticks = 0;
    uint32_t edge_ticks = 0;
    size_t edge_from = (size_t)-1;
    size_t edge_to = (size_t)-1;

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(MOCK_TICK_MS));

        // Garis mengikuti edge yang sedang dilalui executor, diperiksa terhadap
        // graf terpasang: tidak ada edge berarti tidak ada garis (robot keluar lintasan).
        size_t from;
        size_t to;
        bool moving = executor_active_edge(&from, &to);

        if (!moving) {
            // Di node atau saat dwell: jaga garis di bawah robot, tidak dipakai saat itu.
            s_mock_state.color_detected = false;
            s_mock_state.line[0] = 0;
            s_mock_state.line[1] = 1;
            s_mock_state.line[2] = 0;
            edge_from = (size_t)-1;
            edge_to = (size_t)-1;
            edge_ticks = 0;
        } else {
            if (from != edge_from || to != edge_to) {
                // edge baru: mulai ulang jam tempuh.
                edge_from = from;
                edge_to = to;
                edge_ticks = 0;
            }

            const uint8_t* edges = NULL;
            uint8_t weight = 0;
            if (graph_get(&edges)) {
                weight = EDGE_WEIGHT(edges[(from * GRAPH_NODE_COUNT_MAX) + to]);
            }

            if (weight == NO_EDGE) {
                s_mock_state.color_detected = false;
                s_mock_state.line[0] = 0;
                s_mock_state.line[1] = 0;
                s_mock_state.line[2] = 0;
                if (edge_ticks == 0) {
                    ESP_LOGW(TAG, "Mock: no edge %c -> %c in the graph, line lost", (int)(from + 'A'), (int)(to + 'A'));
                }
            } else {
                uint32_t travel = (uint32_t)weight * MOCK_TICKS_PER_WEIGHT;
                // Sisakan setidaknya satu tick bukan-node di awal setiap edge:
                // latch anti-kedatangan-palsu executor perlu melihat penanda node keberangkatan
                // menghilang sebelum menerima penanda berikutnya. Tanpa ini, edge berbobot 1
                // (tempuh 4 tick) akan menjadi jendela node sejak tick pertamanya.
                uint32_t node_ticks = MOCK_NODE_TICKS;
                if (node_ticks >= travel) {
                    node_ticks = (travel > 1) ? travel - 1 : 1;
                }
                if (edge_ticks == 0) {
                    ESP_LOGI(TAG, "Mock edge %c -> %c, weight %u", (int)(from + 'A'), (int)(to + 'A'),
                             (unsigned)weight);
                }
                bool node_window = (edge_ticks + node_ticks) >= travel;

                // Interval edge: hanya sensor tengah yang melihat garis. Interval node
                // (tick terakhir): pola mencerminkan graph pada node kedatangan dan penanda
                // warna menyala pada jendela yang sama persis. Tulis penanda terlebih dahulu:
                // executor mengambil sampelnya pada tick pertama jendela node, sehingga tidak
                // boleh melihat pola cabang sebelum flag warna disetel.
                s_mock_state.color_detected = node_window;
                s_mock_state.line[0] = 0;
                s_mock_state.line[1] = 1;
                s_mock_state.line[2] = 0;

                if (node_window) {
                    // Tengah selalu menyala pada node. Tetangga dipetakan relatif
                    // terhadap arah masuk: +1 = cabang kanan, +3 = cabang kiri,
                    // 0 = lanjut lurus (hanya tengah), 2 = edge masuk di belakang (tidak digambar).
                    int incoming = EDGE_DIR(edges[(from * GRAPH_NODE_COUNT_MAX) + to]);
                    for (size_t n = 0; n < GRAPH_NODE_COUNT_MAX; n++) {
                        uint8_t e = edges[(to * GRAPH_NODE_COUNT_MAX) + n];
                        if (EDGE_WEIGHT(e) == NO_EDGE) {
                            continue;
                        }
                        int delta = (EDGE_DIR(e) - incoming + 4) % 4;
                        if (delta == 1) {
                            s_mock_state.line[2] = 1; // Cabang kanan.
                        } else if (delta == 3) {
                            s_mock_state.line[0] = 1; // Cabang kiri.
                        }
                    }
                }
            }
            edge_ticks++;
        }

        // Tangan di bukaan tempat sampah: setengah periode ada, setengah menjauh.
        s_mock_state.hand_detected = (ticks % (MOCK_HAND_PERIOD_TICKS * 2)) < MOCK_HAND_PERIOD_TICKS;

        if (ticks > 0 && (ticks % MOCK_TRASH_STEP_TICKS) == 0 && s_mock_state.trash_level < 100) {
            s_mock_state.trash_level++;
        }
        if (ticks > 0 && (ticks % MOCK_BATTERY_STEP_TICKS) == 0 && s_mock_state.battery > 0) {
            s_mock_state.battery--;
        }
        ticks++;
    }
}

esp_err_t sensors_init(void) {
    ESP_RETURN_ON_FALSE(xTaskCreate(sensor_mock_task, "Task Sensor Mock", 2048, NULL, 1, NULL) == pdTRUE,
                        ESP_ERR_NO_MEM, TAG, "Failed to create sensor mock task");
    ESP_LOGW(TAG, "Sensor mock active: line/node marker, hand IR, tempat sampah dan baterai are simulated");
    return ESP_OK;
}

void sensors_read_line(int line[SENSORS_LINE_COUNT]) {
    for (int i = 0; i < SENSORS_LINE_COUNT; i++) {
        line[i] = s_mock_state.line[i];
    }
}

bool sensors_is_color_marker_present(void) {
    return s_mock_state.color_detected;
}

float sensors_get_ultrasonic_distance_cm(void) {
    // Mencerminkan rumus nyata agar jarak dan level sampah selalu konsisten.
    float span = SENSORS_TRASH_EMPTY_CM - SENSORS_TRASH_FULL_CM;
    return SENSORS_TRASH_EMPTY_CM - ((float)s_mock_state.trash_level / 100.0f) * span;
}

uint8_t sensors_get_trash_level_percent(void) {
    return s_mock_state.trash_level;
}

bool sensors_is_hand_detected(void) {
    return s_mock_state.hand_detected;
}

uint8_t sensors_get_battery_percent(void) {
    return s_mock_state.battery;
}

void sensors_beep(int ms) {
    vTaskDelay(pdMS_TO_TICKS(ms));
}

#endif
