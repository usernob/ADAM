# Project ADAM - Hardware (KiCad)

Folder ini berisi project KiCad skematik dan library symbol custom untuk modul-modul Project ADAM (ESP32 DevKit V1 38-pin, L298N, buck converter Mini560, sensor garis BFD-1000, TCS3200, FC-51, HC-SR04, servo).

## Isi

- `adam.kicad_pro` — project KiCad.
- `adam.kicad_sch` — skematik utama.
- `sym-lib-table` — registrasi library symbol lokal.
- `symbols/adam.kicad_sym` — symbol custom.
- `sim/` — simulasi SPICE & safety check elektrikal (ngspice).
- `.gitignore` — ignore artifact lokal/generated KiCad.

Komponen pasif (resistor, kapasitor) memakai library standar KiCad (`Device`); modul dan sensor memakai symbol custom (`adam`); net daya memakai library `power`.
