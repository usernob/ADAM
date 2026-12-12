#include "executor.h"

#include "dwell.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "freertos/projdefs.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "graph.h"
#include "graph_fetch.h"
#include "line_follow.h"
#include "motor.h"
#include "mqtt.h"
#include "node_detector.h"
#include "path_resolver.h"
#include "portmacro.h"
#include "protocol.h"
#include "sensors.h"
#include "time_util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static const char* TAG = "executor";

// s_state = aktivitas loop tugas, s_last_published_status = kode status protokol terakhir yang dipublikasikan
// (adam_status_t). OBSTACLE dicadangkan dan tidak lagi dipancarkan.
// STATE_DWELL membedakan "sedang melayani di tutup" dari STATE_IDLE agar kode internal
// dapat membedakan robot idle dari robot yang masih dalam jendela dwell.
typedef enum {
    STATE_IDLE,
    STATE_MOVING,
    STATE_DWELL,
    STATE_ERROR,
} exec_state_t;

static volatile exec_state_t s_state = STATE_IDLE;
typedef struct {
    adam_status_t status;
    uint8_t current_pos[2];
} executor_telemetry_t;
static portMUX_TYPE s_telemetry_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_publish_mutex;
static executor_telemetry_t s_telemetry = {
    .status = ADAM_STATUS_IDLE,
    .current_pos = {'A', 0},
};
static int s_last_published_status = -1;
// next < 0 = tidak ada node berikutnya; lihat publish_state()
#define POS_NEXT_NONE (-1)
static void publish_state(size_t current, int next, adam_status_t status);
static void publish_error(uint16_t req_id, adam_error_t reason);

// Error navigasi: garis hilang saat MOVING dan batas waktu langkah habis.
// bobot edge adalah jarak relatif / estimasi waktu tempuh (1..63), sehingga satu
// batas waktu tetap tidak cocok untuk semua edge: edge berbobot 47 membutuhkan waktu
// jauh lebih lama daripada edge berbobot 1. Anggaran = dasar (manuver belok + margin) + bobot.
#define STEP_TIMEOUT_BASE_MS 10000
#define STEP_TIMEOUT_PER_WEIGHT_MS 1000

static nav_path_t s_nav_path;
static size_t s_step_index = 0;

// State line follower (PID + pelacak garis hilang) dan detektor node.
static line_follower_t s_line_follower;
static node_detector_t s_node_detector;

static int64_t s_step_deadline = 0;
static int64_t s_step_started_ms = 0;
static int32_t s_step_budget_ms = 0;
// Bernilai true hanya saat robot benar-benar mengikuti garis. Tetap false
// selama belok di tempat pada node, agar mock sensor tidak menghabiskan
// bagian awal edge baru yang bukan node saat robot masih berputar. Tanpa ini,
// edge pendek (bobot 1-2) mencapai jendela nodenya saat berputar, penanda mock
// sudah aktif saat executor lanjut, dan latch anti-kedatangan-palsu tidak pernah terlepas.
static volatile bool s_line_active = false;

// Nama log serial saja; tidak pernah dikirim melalui protokol.
static const char* err_name(adam_error_t err) {
    switch (err) {
    case ADAM_ERR_NO_PATH:
        return "NO_PATH";
    case ADAM_ERR_LINE_LOST:
        return "LINE_LOST";
    case ADAM_ERR_NODE_TIMEOUT:
        return "NODE_TIMEOUT";
    case ADAM_ERR_FETCH_FAILED:
        return "FETCH_FAILED";
    default:
        return "UNKNOWN";
    }
}

adam_status_t executor_status(void) {
    portENTER_CRITICAL(&s_telemetry_lock);
    adam_status_t status = s_telemetry.status;
    portEXIT_CRITICAL(&s_telemetry_lock);
    return status;
}

#ifdef ADAM_SENSOR_MOCK
// Dukungan mock sensor: mengekspos edge yang sedang dilalui agar mock garis mengikuti
// graf yang sebenarnya (sensors.c). Pembacaan saja pada status navigasi executor;
// hanya dikompilasi pada build mock.
bool executor_active_edge(size_t* from, size_t* to) {
    if (s_state != STATE_MOVING || !s_line_active || s_step_index == 0 || s_step_index >= s_nav_path.len) {
        return false;
    }
    *from = s_nav_path.path[s_step_index - 1];
    *to = s_nav_path.path[s_step_index];
    return true;
}
#endif

void executor_publish_telemetry(void) {
    if (s_publish_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_publish_mutex, portMAX_DELAY);
    portENTER_CRITICAL(&s_telemetry_lock);
    executor_telemetry_t snapshot = s_telemetry;
    portEXIT_CRITICAL(&s_telemetry_lock);

    mqtt_publish(MQTT_CURRENT_POS_TOPIC, (const char*)snapshot.current_pos, sizeof(snapshot.current_pos), 1, true);
    mqtt_publish_u8(MQTT_STATUS_TOPIC, (uint8_t)snapshot.status, 1, true);
    xSemaphoreGive(s_publish_mutex);
}

// Status boot: sebelum online = 1, handler koneksi sudah mempublikasikan snapshot telemetri;
// di sini keputusan boot ditetapkan - ERROR (dengan error FETCH_FAILED) jika semua
// percobaan gagal, IDLE setelah graf terpasang.
// @return true jika status sudah ditetapkan dan loop tugas boleh berjalan.
static bool wait_boot_status(void) {
    // Baca status milik graph_fetch sendiri, bukan meminta graph_fetch mendorong status ke sini.
    // graph_fetch adalah pemilik status "fetch failed", sehingga kita mengambilnya dari sana.
    if (!graph_fetch_success()) {
        // error(req_id = 0, FETCH_FAILED) + ERROR, graph_versi tetap 0:
        // robot tidak menerima job sampai reset atau reboot.
        publish_error(0, ADAM_ERR_FETCH_FAILED);
        publish_state(path_resolver_current(), POS_NEXT_NONE, ADAM_STATUS_ERROR);
        ESP_LOGE(TAG, "Fetch failed, entering ERROR");
        return true;
    }
    if (!graph_ready()) {
        return false;
    }
    publish_state(path_resolver_current(), POS_NEXT_NONE, ADAM_STATUS_IDLE);
    return true;
}

// current_pos = [current:1][next:1], retain; next = 0x00 saat tidak menuju node mana pun.
// next adalah *indeks* node, sehingga perlu nilai "tidak ada" sendiri: 0 adalah node 'A',
// sedangkan sentinel protokol untuk "tidak ada node berikutnya" adalah 0x00. Meneruskan 0
// di sini akan melaporkan "tidak ada tujuan" saat robot menuju Home.
// Mutex menserialisasi pembaruan status dengan pemutaran ulang MQTT melalui kedua pemanggilan publish;
// critical section melindungi snapshot bersama yang kecil itu sendiri.
static void publish_state(size_t current, int next, adam_status_t status) {
    uint8_t pos[2] = {(uint8_t)(current + 'A'), (uint8_t)(next >= 0 ? next + 'A' : 0)};
    bool status_changed;

    xSemaphoreTake(s_publish_mutex, portMAX_DELAY);
    portENTER_CRITICAL(&s_telemetry_lock);
    status_changed = s_last_published_status != (int)status;
    s_telemetry.status = status;
    s_telemetry.current_pos[0] = pos[0];
    s_telemetry.current_pos[1] = pos[1];
    if (status_changed) {
        s_last_published_status = (int)status;
    }
    portEXIT_CRITICAL(&s_telemetry_lock);

    mqtt_publish(MQTT_CURRENT_POS_TOPIC, (const char*)pos, sizeof(pos), 1, true);
    if (status_changed) {
        mqtt_publish_u8(MQTT_STATUS_TOPIC, (uint8_t)status, 1, true);
    }
    xSemaphoreGive(s_publish_mutex);
}

// Publikasikan level sampah tepat setelah tutup ditutup; saat boot nilai ini dikirim
// melalui handler koneksi MQTT.
static void publish_trash(void) {
    uint8_t trash = sensors_get_trash_level_percent();
    mqtt_publish_u8(MQTT_TRASH_TOPIC, trash, 1, true);
}

// Parkir otomatis: saat dwell selesai dan tempat sampah sudah mencapai ambang penuh,
// buat job internal kembali ke Home agar robot tidak memblokir node layanan
// saat tempat sampah penuh (gateway tetap menolak panggilan baru dengan TRASH_FULL/bin_full).
// Dilewati saat sudah di Home; pengosongan dilakukan di sana dan nilai trash baru akan
// dikirim pada reset/dwell berikutnya.
static void maybe_auto_park(void) {
    if (path_resolver_current() == 0) {
        return;
    }
    uint8_t trash = sensors_get_trash_level_percent();
    if (trash < SENSORS_TRASH_FULL_PERCENT) {
        return;
    }
    ESP_LOGW(TAG, "tempat sampah full at %d%%, auto-parking to home", (int)trash);
    mqtt_enqueue_internal_home();
}

// Satu dwell pada node tujuan: publikasikan DWELL, jalankan jendela dwell yang memblokir,
// lalu kembali ke IDLE. Pengembalian status bersyarat karena executor_set_error() dapat
// dipanggil dari tugas Route Finder saat dwell_run() memblokir; status ERROR tidak boleh
// ditimpa menjadi IDLE.
static void run_dwell(size_t node) {
    s_state = STATE_DWELL;
    publish_state(node, POS_NEXT_NONE, ADAM_STATUS_DWELL);
    dwell_run();
    publish_trash();

    if (s_state != STATE_DWELL) {
        ESP_LOGW(TAG, "Dwell ended with state %d already taken over, not settling to IDLE", (int)s_state);
        return;
    }
    s_state = STATE_IDLE;
    publish_state(node, POS_NEXT_NONE, ADAM_STATUS_IDLE);
    maybe_auto_park();
}

// [req_id:2 LE][code:1], QoS 1, tanpa retain. ID berasal dari pemanggil agar
// tidak pernah usang; 0 untuk error yang tidak terkait request mana pun.
// Penulis tunggal untuk adam/srv/error.
static void publish_error(uint16_t req_id, adam_error_t reason) {
    adam_req_t data = {
        .id = req_id,
        .code = reason,
    };
    mqtt_publish(MQTT_ERROR_TOPIC, (const char*)&data, 3, 1, false);
}

void executor_set_error(uint16_t req_id, adam_error_t reason) {
    if (s_state == STATE_ERROR) {
        // Sudah dwell: transisi status tidak boleh diulang, tetapi kegagalan
        // tetap harus sampai ke gateway - misalnya job yang masuk saat jendela
        // ERROR melaporkan kesalahannya di sini.
        publish_error(req_id, reason);
        ESP_LOGE(TAG, "Already in ERROR: %s reported without re-entering", err_name(reason));
        return;
    }
    s_state = STATE_ERROR;

    // Motor dihentikan dan tutup ditutup.
    motor_halt();
    dwell_close_lid();
    // Kosongkan semua queue.
    path_resolver_flush_paths();
    mqtt_flush_jobs();

    publish_error(req_id, reason);
    // Perbarui current_pos dan status dalam satu transaksi snapshot.
    publish_state(path_resolver_current(), POS_NEXT_NONE, ADAM_STATUS_ERROR);
    ESP_LOGE(TAG, "ERROR: %s, waiting for admin reset", err_name(reason));
}

// Dinaikkan oleh tugas MQTT saat reset admin diterima. Hanya berupa flag:
// loop executor adalah satu-satunya penulis s_nav_path/s_state, sehingga request
// lintas tugas tidak dapat menimbulkan balapan pada status navigasi.
static volatile bool s_reset_pending = false;

void executor_request_reset(void) {
    s_reset_pending = true;
}

// Reset admin mengembalikan status ke kondisi awal, seperti reboot tanpa memutus daya:
// bersihkan seluruh status internal, paksa posisi logis ke Home menghadap utara
// (menempatkan robot di sana adalah prasyarat operasional yang tidak dapat diverifikasi firmware),
// ambil ulang graph dengan aturan boot, dan publikasikan ulang seluruh telemetri retain
// agar status usang (misalnya trash yang dikosongkan di Home) diperbarui. Reset tidak pernah
// mendapat ack/error; keberhasilan ditandai oleh IDLE + [A][0] retain dan graph_version yang sesuai.
static void perform_reset(void) {
    ESP_LOGW(TAG, "Admin reset: clearing state, re-fetch graph, force [A][0] north");

    motor_halt();
    dwell_close_lid();
    path_resolver_flush_paths();
    mqtt_flush_jobs();
    s_nav_path.len = 0;
    s_step_index = 0;
    node_detector_reset(&s_node_detector);
    line_follower_reset(&s_line_follower);

    path_resolver_set_current(0);
    motor_turn_to_heading(DIR_NORTH);
    publish_state(0, POS_NEXT_NONE, ADAM_STATUS_IDLE);

    // Ambil ulang dengan aturan boot: versi 0 saat memuat, dan jika gagal versi tetap 0
    // sehingga setiap gerbang menolak job. Pengambilan berjalan di tugasnya sendiri
    // karena stack 4 KB tugas ini tidak cukup untuk handshake TLS.
    graph_invalidate();
    mqtt_publish_graph_version(0);
    if (graph_fetch_rerun()) {
        // Publikasikan ulang seluruh telemetri retain meskipun tidak ada yang berubah.
        s_last_published_status = -1; // Mengarahkan publikasi status agar tetap dikirim.
        publish_state(0, POS_NEXT_NONE, ADAM_STATUS_IDLE);
        uint8_t battery = sensors_get_battery_percent();
        uint8_t trash = sensors_get_trash_level_percent();
        mqtt_publish_u8(MQTT_BATTERY_TOPIC, battery, 1, true);
        mqtt_publish_u8(MQTT_TRASH_TOPIC, trash, 1, true);
        s_state = STATE_IDLE;
        ESP_LOGI(TAG, "Reset done: IDLE at [A][0], versi graph %d", (int)graph_version());
    } else {
        publish_error(0, ADAM_ERR_FETCH_FAILED);
        publish_state(0, POS_NEXT_NONE, ADAM_STATUS_ERROR);
        s_state = STATE_ERROR;
        ESP_LOGE(TAG, "graph re-fetch failed, staying in ERROR");
    }
}

// Berputar ke arah edge dan mengatur ulang batas waktu.
// @return false jika edge tidak valid pada graf yang terpasang.
static bool move_begin_step(void) {
    s_line_active = false;
    node_detector_cancel_approach(&s_node_detector);

    size_t from = s_nav_path.path[s_step_index - 1];
    size_t to = s_nav_path.path[s_step_index];

    const uint8_t* edges;
    if (!graph_get(&edges)) {
        return false;
    }

    uint8_t edge = edges[(from * GRAPH_NODE_COUNT_MAX) + to];
    if (EDGE_WEIGHT(edge) == NO_EDGE) {
        return false;
    }

    motor_turn_to_heading((dir_t)EDGE_DIR(edge));
    s_state = STATE_MOVING;

    // Awal edge memasuki status MOVING; perbarui status dan current_pos secara atomik.
    publish_state(from, (int)to, ADAM_STATUS_MOVING);

    // Batas waktu per edge: dasar tetap ditambah satu detik per satuan bobot.
    s_step_budget_ms = STEP_TIMEOUT_BASE_MS + ((int32_t)EDGE_WEIGHT(edge) * STEP_TIMEOUT_PER_WEIGHT_MS);
    s_step_started_ms = now_ms();
    s_step_deadline = s_step_started_ms + s_step_budget_ms;
    line_follower_reset(&s_line_follower);

    ESP_LOGI(TAG, "Step %d/%d: %c -> %c dir %s weight %u (timeout %d ms)", (int)s_step_index, (int)s_nav_path.len - 1,
             (int)(from + 'A'), (int)(to + 'A'), STR_DIR[EDGE_DIR(edge)], (unsigned)EDGE_WEIGHT(edge),
             (int)s_step_budget_ms);

    // Pengikutan garis dimulai setelah belokan dan publikasi telemetri, agar bagian
    // awal edge yang bukan node tidak terhabiskan selama manuver.
    s_line_active = true;
    return true;
}

// Satu iterasi MOVING: PID, deteksi node, LINE_LOST, timeout.
static void moving_tick(void) {
    int line[SENSORS_LINE_COUNT];
    sensors_read_line(line);
    int pattern = line_pattern(line);

    motor_calibration_t cal;
    motor_get_calibration(&cal);

    // LINE_LOST: tidak ada sensor yang melihat garis. Selama jendela approach,
    // batas diperpanjang dengan node_approach_ms agar approach tidak berubah
    // menjadi error garis hilang.
    const int64_t limit_ms = line_lost_limit_ms(s_node_detector.approaching, cal.node_approach_ms);
    if (line_follower_line_lost(&s_line_follower, pattern != 0, now_ms(), limit_ms)) {
        ESP_LOGE(TAG, "Line lost (3 sensors blank > %lld ms)", (long long)limit_ms);
        executor_set_error(s_nav_path.job.req.id, ADAM_ERR_LINE_LOST);
        return;
    }

    // Line follower PID: error garis berbobot -1..1 dengan kemudi diferensial.
    int left_duty;
    int right_duty;
    line_follower_step(&s_line_follower, line, &left_duty, &right_duty);
    motor_set_speed(left_duty, right_duty);

    // Deteksi kedatangan node: sampel penanda dijadwalkan agar pembacaan TCS3200
    // tidak memblokir loop kontrol; debounce, fallback cabang, latch, dan jendela
    // approach ditangani node_detector.
    const int64_t now = now_ms();
    if (node_detector_marker_due(&s_node_detector, now)) {
        node_detector_marker_sample(&s_node_detector, sensors_is_color_marker_present(), now);
    }
    const bool was_approaching = s_node_detector.approaching;
    const bool node_detected = node_detector_update(&s_node_detector, pattern, now, cal.node_approach_ms);
    if (!was_approaching && s_node_detector.approaching) {
        ESP_LOGI(TAG, "Node detected: approach %d ms before stopping", cal.node_approach_ms);
    }

    if (!node_detected) {
        // Batas waktu langkah habis: node tidak tercapai.
        if (now_ms() > s_step_deadline) {
            ESP_LOGE(TAG,
                     "Step %d/%d not finished in %lld ms (budget %d ms, pattern=0x%X marker=%d "
                     "branch_streak=%d wait_marker_clear=%d)",
                     (int)s_step_index, (int)s_nav_path.len - 1, (long long)(now_ms() - s_step_started_ms),
                     (int)s_step_budget_ms, pattern, (int)s_node_detector.marker_present,
                     s_node_detector.branch_streak, (int)s_node_detector.wait_clear);
            executor_set_error(s_nav_path.job.req.id, ADAM_ERR_NODE_TIMEOUT);
            return;
        }
        return; // node belum tercapai; PID tetap berjalan.
    }

    // Kedatangan node yang valid.
    motor_halt();
    s_line_active = false;
    ESP_LOGI(TAG, "node detected (marker: %s)",
             s_node_detector.marker_present ? "TCS3200 color" : "line branch fallback");

    size_t to = s_nav_path.path[s_step_index];
    node_detector_reset(&s_node_detector);
    path_resolver_set_current(to);
    s_step_index++;

    // Home (node A): hadap utara kembali.
    if (to == 0) {
        motor_turn_to_heading(DIR_NORTH);
    }

    if (s_step_index >= s_nav_path.len) {
        // lintasan selesai; publikasikan tujuan dengan status akhirnya secara langsung.
        if (s_nav_path.job.internal) {
            // Parkir otomatis: tidak ada dwell pada perjalanan internal ke Home,
            // langsung kembali ke IDLE di Home.
            publish_state(to, POS_NEXT_NONE, ADAM_STATUS_IDLE);
            s_state = STATE_IDLE;
            ESP_LOGI(TAG, "Auto-park finished, back to IDLE at %c", (int)(to + 'A'));
            return;
        }

        // Lakukan dwell pada node tujuan setelah perjalanan normal.
        ESP_LOGI(TAG, "Normal navigation finished, dwell on %c", (int)(to + 'A'));
        run_dwell(to);
        return;
    }

    // Kedatangan perantara tetap MOVING sambil menunjuk ke node berikutnya.
    publish_state(to, (int)s_nav_path.path[s_step_index], ADAM_STATUS_MOVING);

    // Mulai edge berikutnya; move_begin_step mempublikasikan snapshot [from][to]-nya.
    // Pencarian edge yang gagal langsung bertransisi ke ERROR.
    if (!move_begin_step()) {
        executor_set_error(s_nav_path.job.req.id, ADAM_ERR_NO_PATH);
        return;
    }
}

// Satu iterasi IDLE: ambil lintasan dari Route Finder dan mulai navigasi.
static void idle_tick(void) {
    nav_path_t nav;
    if (!path_resolver_get_nav(&nav)) {
        vTaskDelay(pdMS_TO_TICKS(50));
        return;
    }

    if (nav.len == 0 || nav.len > NAV_MAX_NODES) {
        ESP_LOGW(TAG, "Lintasan tidak valid (len=%d), dibuang", (int)nav.len);
        return;
    }

    s_nav_path = nav;
    s_step_index = 1;
    node_detector_reset(&s_node_detector); // node keberangkatan belum ditinggalkan, sehingga deteksi ditahan.

    if (s_nav_path.len == 1) {
        if (s_nav_path.job.internal) {
            // Parkir otomatis saat sudah berada di Home: tanpa dwell, langsung kembali ke IDLE.
            motor_turn_to_heading(DIR_NORTH);
            publish_state(path_resolver_current(), POS_NEXT_NONE, ADAM_STATUS_IDLE);
            s_state = STATE_IDLE;
            ESP_LOGI(TAG, "Auto-park: already on home, back to IDLE");
            return;
        }
        // Tujuan sama dengan posisi saat ini: langsung lakukan dwell tanpa bergerak.
        ESP_LOGI(TAG, "Already on the target node, dwell right away");
        run_dwell(s_nav_path.path[0]);
        return;
    }

    if (!move_begin_step()) {
        executor_set_error(nav.job.req.id, ADAM_ERR_NO_PATH);
    }
}

static void executor_task(void* pvParameters) {
    ESP_LOGI(TAG, "Task Executor ON: PID 100 Hz (Kp=%d, Kd=%d), core 1, prio 3", (int)LINE_PID_KP, (int)LINE_PID_KD);

    // Tidak ada status sebelum Task Fetch selesai: IDLE hanya jika graf valid tersedia,
    // ERROR jika semua 3 percobaan gagal.
    while (!wait_boot_status()) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    for (;;) {
        // Reset admin hanya diterima saat IDLE atau ERROR; tugas MQTT hanya menaikkan flag,
        // dan flag dikonsumsi di sini, yaitu titik saat executor memegang status navigasi.
        // Saat melayani (MOVING/DWELL), flag diabaikan tanpa respons.
        if (s_reset_pending) {
            s_reset_pending = false;
            if (s_state == STATE_IDLE || s_state == STATE_ERROR) {
                perform_reset();
            } else {
                ESP_LOGW(TAG, "Reset ignored while serving (state %d)", (int)s_state);
            }
        }

        switch (s_state) {
        case STATE_MOVING:
            moving_tick();
            vTaskDelay(pdMS_TO_TICKS(LINE_PID_LOOP_MS));
            break;

        case STATE_IDLE:
            idle_tick();
            break;

        case STATE_DWELL:
            // Tidak tercapai saat dwell_run() memblokir tugas itu sendiri; dipertahankan agar
            // status yang diserahkan dari tugas lain tidak jatuh ke `default`
            // dan berputar tanpa yield.
            motor_halt();
            vTaskDelay(pdMS_TO_TICKS(50));
            break;

        case STATE_ERROR:
            // robot tetap di tempat dan menunggu admin;
            // flag reset yang dikonsumsi di atas adalah satu-satunya jalan keluar.
            motor_halt();
            vTaskDelay(pdMS_TO_TICKS(200));
            break;

        default:
            break;
        }
    }
}

esp_err_t executor_init(void) {
    s_publish_mutex = xSemaphoreCreateMutex();
    if (s_publish_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(executor_task, "Task Executor", 4096, NULL, 3, NULL, 1) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
