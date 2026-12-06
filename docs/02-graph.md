# 2. Arsitektur Lingkungan & Model graf

*Bagian dari spesifikasi Project ADAM - indeks: [README.md](../README.md)*

Lingkungan operasional robot direpresentasikan sebagai **graf tak berarah berbobot (*weighted undirected graph*) G = (V, E)**:

* **Node (V)**: Titik pada lintasan yang menjadi lokasi pemberhentian/panggilan robot, diberi label huruf kapital **`A`-`Z`**, unik, dengan `A` wajib ada sebagai Home. **Node bukan hanya persimpangan**: node dapat berada di tengah lintasan lurus (derajat 2), di ujung garis (*dead end*, derajat 1), atau menjadi satu-satunya node pada graf (derajat 0). Setiap titik dengan **lebih dari dua edge (derajat 3-4) merupakan node**, tetapi node tidak harus berderajat > 2. Derajat maksimal 4 karena hanya ada satu edge per arah mata angin. Satu graf berisi **maksimal 26 node**. Label seperti `AA`, angka, atau huruf kecil tidak valid. Label **tidak harus berurutan**; contoh `A, C, F` valid selama tidak ada duplikasi dan graf terhubung dari `A`.
* **Edge (E)**: Lintasan garis hitam yang menghubungkan antar node.
* **Bobot (W)**: Jarak relatif atau estimasi waktu tempuh (nilai rentang 1 sampai 63).
* **Kapasitas edge**: Maksimal 4 edge per node, sejajar dengan arah mata angin (**Utara, Timur, Selatan, Barat**), **dengan satu edge per arah mata angin per node** - karena robot hanya mengetahui arah hadap (N/E/S/W), dua edge yang searah dari node yang sama membuat tujuan belokan ambigu dan tidak dapat dieksekusi.

Index node internal firmware selalu `label - 'A'`, yaitu `A = 0` sampai `Z = 25`. Karena itu label tidak perlu berurutan: graf dengan label `A, C, F` memakai index `0, 2, 5`, sedangkan baris/kolom untuk label yang tidak aktif bernilai nol. Jumlah node aktif `N` adalah banyaknya label, bukan nilai huruf tertinggi. Representasi di API dan MQTT tetap memakai byte ASCII huruf, bukan index biner.

```text
       [Node A] (Home / initial node)
          |
  (N=0)   | (bobot = 12)
          v
       [Node B] <--(E=1, W=5)--> [Node C]
```

## 2.1 Enkoding memori data graf (Bit-Packing Matriks)

Graf disimpan dalam bentuk **Matriks 1D Byte Array** berukuran tetap `26 x 26` byte (676 byte). Setiap elemen matriks (1 byte = 8 bit) merepresentasikan hubungan dari node i ke node j, dengan index `i = label_i - 'A'` dan `j = label_j - 'A'`. Baris/kolom untuk label yang tidak aktif berisi nol. Jumlah node aktif `N` (`1..26`) hanya metadata untuk validasi dan UI, bukan ukuran matriks.

| Position Bit | Panjang Bit | Deskripsi Data | Rentang Nilai |
| :--- | :--- | :--- | :--- |
| **Bit 0 - 1** | 2 bit | Arah mata angin (*direction*) | `00` (Utara), `01` (Timur), `10` (Selatan), `11` (Barat) |
| **Bit 2 - 7** | 6 bit | Bobot lintasan (*weight*) | 1 - 63 (0 = Tidak ada hubungan/edge) |

#### Format byte matriks:

```text
  Bit 7   Bit 6   Bit 5   Bit 4   Bit 3   Bit 2   Bit 1   Bit 0
+-------+-------+-------+-------+-------+-------+-------+-------+
|                    WEIGHT (Bit 7 ... Bit 2)         |  DIR1 | DIR0 |
+-------+-------+-------+-------+-------+-------+-------+-------+
|<----------------- WEIGHT ----------------->|<-- DIRECTION -->|
```

> **Aturan graf tak berarah (arah anti-simetris)**:
>
> Jika A -> B berarah **Utara (`00`)** dengan bobot `W`, maka B -> A secara otomatis disimpan berarah **Selatan (`10`)** dengan bobot `W` yang sama pada matriks. Input API cukup memuat satu edge per pasangan node; reverse edge diturunkan oleh gateway.

Firmware menyimpan graf dalam **kapasitas tetap 26 x 26 byte (676 byte)**. Jumlah node aktif dapat lebih kecil dari 26, tetapi tidak ada realokasi matriks saat runtime. `GET /graph.bin` juga selalu mengirim 676 byte; label yang tidak aktif bernilai nol. Batas 26 berasal dari label `A`-`Z`, bukan dari ukuran field 1 byte. Jika diperlukan lebih dari 26 node, protokol ID node harus diubah secara eksplisit; matriks tidak diperbesar secara dinamis.

### 2.1.1 Aturan validasi graf

Gateway wajib menolak graf yang tidak memenuhi aturan berikut:

* `nodes` unik, hanya `A`-`Z`, maksimal 26, dan wajib memuat `A`.
* Label tidak harus contiguous; `A, C, F` valid.
* Tidak ada self-loop.
* Tidak ada duplicate pair; satu pasangan node hanya boleh muncul sekali.
* `weight` bernilai `1..63`.
* `direction` hanya `N`, `E`, `S`, atau `W`.
* Maksimal satu edge per arah mata angin per node.
* Graf terhubung dari `A` melalui edge undirected. Graf satu node `["A"]` tanpa edge valid.
* Reverse edge dibuat otomatis dan tidak boleh dikirim sebagai edge kedua untuk pasangan yang sama.

## 2.2 Siklus versi & Deployment graf

Graf adalah **artefak deployment**, bukan state yang diubah saat robot bekerja:

* Gateway menyimpan graf aktif beserta versinya (diekspos sebagai `X-Graph-Version`) dan riwayat versi di SQLite.
* Robot hanya memuat graf dari `GET /graph.bin` **saat boot**.
* Perubahan graf tidak dikirim ke robot saat runtime. Gateway menahan dispatch sampai `graph_version` yang dilaporkan robot sama dengan versi graf aktif.
* Saat versi belum cocok, panggilan baru ditolak `503 graph_update`; tidak ada request yang masuk queue.
* Graf aktif di Robot tidak boleh berubah saat ada job berjalan atau request `queued`. `POST /save` hanya boleh dilakukan saat tidak ada job aktif dan queue kosong.
* Graf baru hanya sah jika cocok dengan marka/lintasan fisik di lantai. Robot harus dimatikan sebelum dipindahkan, lalu dinyalakan di Home `A` menghadap Utara. Perubahan lantai dilakukan saat Robot tidak bergerak.
* Robot mencoba fetch graf maksimal 3 kali saat boot. Jika gagal, Robot mem-publish `error` `FETCH_FAILED`, `graph_version = 0` dan `status = ERROR`; tidak ada retry otomatis - reset atau reboot mengulang fetch.
* Admin reset **memuat ulang** Graf (`GET /graph.bin`, lihat [docs/07-firmware.md](07-firmware.md) bagian 7.3.2). Graf baru berlaku setelah robot reboot **atau** reset, dengan prasyarat yang sama: robot di Home `A` menghadap Utara. Tidak ada refresh graf melalui MQTT.
* Rollback membuat versi baru dari snapshot graf lama; nomor versi tidak pernah diturunkan.

## 2.3 Deteksi fisik Node (Color Marker + Pola Garis)

Node adalah titik pada path, **bukan hanya persimpangan**. Untuk mengenali titik node saat Robot bergerak:

* Setiap titik Node diberi **marka penanda warna khusus** (*Color Marker*) pada lintasan garis hitam.
* Robot menggunakan **Sensor Warna TCS3200** yang dipasang di atas garis, bersamaan dengan array sensor *line-follower* BFD-1000. Firmware memakai **3 channel aktif** (kiri, tengah, kanan); pemetaan GPIO ada di [docs/08-wiring.md](08-wiring.md).
* **Detektor utama adalah color marker**, bukan pola `0b111`. Marker dibaca berkala (`NODE_MARKER_SAMPLE_MS`, default 100 ms) dan di-*debounce* selama `NODE_MARKER_RUNS` (default 2) pembacaan berturut-turut. Node tanpa cabang samping - di tengah lintasan lurus (derajat 2) atau di ujung garis (derajat 1) - hanya dapat dideteksi melalui marker.
* Pola sensor garis mengikuti topologi node dan **bukan** syarat deteksi:

| Derajat node | Topologi | Pola garis (kiri/tengah/kanan) |
| :--- | :--- | :--- |
| 0 | satu-satunya node pada graf | tidak relevan (tidak ada path) |
| 1 | ujung garis (*dead end*) | `0b010` - hanya tengah |
| 2 | lurus (edge masuk dan keluar searah) | `0b010` - hanya tengah |
| 2 | belok (edge keluar 90 derajat) | `0b011` (kiri) atau `0b110` (kanan) |
| 3 | pertigaan | `0b011`/`0b110` bila ada cabang lurus, `0b111` bila dua cabang samping |
| 4 | perempatan | `0b111` |

* **Fallback** bila sensor warna tidak berfungsi atau tidak tersedia: node dianggap tiba saat pola cabang - sensor tengah **dan minimal satu sisi** - bertahan `NODE_BRANCH_RUNS` (default 3) siklus kontrol berturut-turut. Fallback ini hanya berlaku untuk node dengan cabang samping (belok/pertigaan/perempatan); node lurus dan ujung garis tetap memerlukan marker.
* Deteksi node yang tervalidasi memicu logika belokan/pemberhentian pada *Task Executor*.
* Setelah satu node terdeteksi, marker harus hilang dari pandangan sensor (dan pola cabang hilang pada lintasan fallback) sebelum node berikutnya boleh dilaporkan, agar satu node tidak terdeteksi dua kali.
