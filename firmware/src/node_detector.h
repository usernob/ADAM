#ifndef SRC_NODE_DETECTOR_H
#define SRC_NODE_DETECTOR_H

#include <stdbool.h>
#include <stdint.h>

// Jadwal sampling penanda warna. Satu pembacaan TCS3200 memblokir loop
// kontrol, jadi sampel diambil berkala (timeout kanal sudah dipendekkan).
#define NODE_MARKER_SAMPLE_MS 20
// Jumlah sampel penanda warna berturut-turut sebelum penanda dianggap ada.
#define NODE_MARKER_RUNS 2
// Jumlah loop pola cabang berturut-turut untuk fallback tanpa penanda.
#define NODE_BRANCH_RUNS 3

// Mask pola 3 sensor garis: bit0 = kiri, bit1 = tengah, bit2 = kanan.
#define NODE_PATTERN_CENTER 0b010
#define NODE_PATTERN_SIDES 0b101

// Detektor kedatangan node: debounce penanda warna, fallback pola cabang,
// latch anti-kedatangan-palsu, dan jendela approach sebelum berhenti.
typedef struct {
    int marker_streak;
    int branch_streak;
    bool marker_present;
    bool wait_clear;
    bool approaching;
    int64_t approach_until_ms;
    int64_t next_marker_sample_ms;
} node_detector_t;

// Reset penuh: dipakai saat boot, reset admin, atau awal lintasan baru.
void node_detector_reset(node_detector_t* det);

// Batalkan jendela approach tanpa mengubah latch penanda.
void node_detector_cancel_approach(node_detector_t* det);

// True jika sudah waktunya membaca sensor penanda warna.
bool node_detector_marker_due(const node_detector_t* det, int64_t now);

// Catat satu sampel penanda dan jadwalkan sampel berikutnya.
void node_detector_marker_sample(node_detector_t* det, bool present, int64_t now);

// Evaluasi satu loop line follower.
// @param pattern mask 3-bit hasil pembacaan tiga sensor garis.
// @param now waktu sekarang dalam ms.
// @param approach_ms durasi tetap mengikuti garis setelah node terdeteksi.
// @return true saat node dianggap tercapai dan robot harus berhenti.
bool node_detector_update(node_detector_t* det, int pattern, int64_t now, int approach_ms);

#endif
