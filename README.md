# Project ADAM

**Automated Dustbin And Management** - sistem robot tempat sampah otomatis berbasis *Autonomous Mobile Robot* (AMR). Robot bernavigasi menyusuri garis hitam (*line follower*) di area indoor tertutup, mencari lintasan terpendek dengan **Dijkstra** yang dijalankan langsung di mikrokontroler berdasarkan graf berbobot (*weighted undirected graph*).

## Fitur Utama

* **Navigasi otonom**: Dijkstra lokal di ESP32, graf berbobot dengan arah mata angin (max 4 edge per node, 1 edge per arah), maksimal 26 node berlabel `A`-`Z` yang unik, dengan `A` wajib ada; label tidak harus berurutan.
* **Pemanggilan via web**: halaman panggil cepat per node (QR Code di titik fisik), visualisasi graf *real-time*, dan deduplikasi target.
* **Queue terpusat**: satu gateway memegang queue, mengirim satu job pada satu waktu, dan hanya melanjutkan setelah robot kembali `IDLE` dengan versi graf yang cocok.
* **Graf boot-only**: graf dimuat saat boot atau admin reset ke buffer tetap 26 x 26 byte; perubahan graf berlaku setelah reboot/reset, bukan di tengah job.
* **Telemetri MQTT**: posisi `current`/`next`, status, versi graf, baterai, dan kapasitas tempat sampah - wire format biner 1-4 byte per pesan.
* **Admin-only auth**: pengguna publik tidak memerlukan akun; sesi login hanya digunakan admin.
* **Error dan pemulihan**: deteksi garis hilang/step timeout -> motor berhenti; admin mengangkut robot ke Home lalu mereset - reset = state awal + unduh ulang graf (satu-satunya pemulihan tanpa mematikan daya).
* **Interaksi tempat sampah**: sensor IR tangan di dekat bukaan memperpanjang timer dwell; servo membuka/menutup tutup otomatis.

## Arsitektur Tingkat Tinggi

```text
[ Browser ]
    |
    | HTTPS + SSE
    v
[ reverse proxy TLS ] -> [ gateway ]
                                         |-- REST API + SSE
                                         |-- queue + dispatch
                                         |-- SQLite
                                         `-- MQTT client
                                                |
                                                | MQTT (localhost / WSS)
                                                v
                                          [ MQTT broker ]
                                                |
                                                | MQTT (WSS 443)
                                                v
                                         [ robot ADAM ]
                                                |
                                                | GET /graph.bin (HTTP, saat boot)
                                                v
                                          [ gateway ]
```

Dalam topologi contoh, gateway dan broker MQTT berjalan pada satu host terpusat. Komponen infrastruktur seperti tunnel, proxy, dan broker merupakan contoh dan dapat diganti sesuai kebutuhan. Browser tidak pernah terhubung langsung ke MQTT; seluruh *live update* datang dari SSE. Detail topologi ada di [Panduan deployment](docs/10-deployment.md).

## Dokumentasi Teknis

| Dokumen | Isi |
| :--- | :--- |
| [docs/02-graph.md](docs/02-graph.md) | Model graf berbobot, label `A`-`Z` unik/non-contiguous, aturan edge, matriks tetap 26 x 26, siklus versi |
| [docs/03-navigation.md](docs/03-navigation.md) | Boot state, heading control, tabel manuver belokan |
| [docs/04-dwell.md](docs/04-dwell.md) | Dwell time & interaksi tempat sampah di node tujuan |
| [docs/05-web.md](docs/05-web.md) | Halaman web, queue & deduplikasi, admin auth, stream real-time via SSE |
| [docs/06-protocol.md](docs/06-protocol.md) | HTTP API, riwayat graf, queue, versi graf gate, wire format MQTT (`req_id`, ack/error, current/next) |
| [docs/07-firmware.md](docs/07-firmware.md) | Task FreeRTOS, mailbox 1 slot, graf boot-only, ack/error, recovery |
| [docs/08-wiring.md](docs/08-wiring.md) | Wiring dan pemetaan pin: power baterai, L298N, motor, sensor, servo, battery ADC, diagram, serta verifikasi ngspice |
| [docs/09-roadmap.md](docs/09-roadmap.md) | Pengembangan Phase 2 |
| [docs/10-deployment.md](docs/10-deployment.md) | Topologi contoh, deployment graf, admin CLI, backup, dan opsi MQTT |
