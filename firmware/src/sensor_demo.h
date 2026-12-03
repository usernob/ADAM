#ifndef SRC_SENSOR_DEMO_H
#define SRC_SENSOR_DEMO_H

#ifdef ADAM_SENSOR_DEMO

// Demo sensor: inisialisasi sensor lalu mencetak nilai pembacaan berkala ke
// console UART0. Tidak memakai WiFi, MQTT, motor, atau navigasi.
void sensor_demo_run(void);

#endif // ADAM_SENSOR_DEMO

#endif // SRC_SENSOR_DEMO_H
