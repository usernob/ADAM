#ifndef SRC_CONTROL_DEMO_H
#define SRC_CONTROL_DEMO_H

#ifdef ADAM_CONTROL_DEMO

// Console kontrol interaktif lewat UART0 (monitor serial): motor L298N, servo
// tutup tempat sampah, dan pembacaan sensor yang dicetak berkala. Fungsi ini
// memblokir selamanya; motor tetap diam sampai perintah diterima.
void control_demo_run(void);

#endif

#endif
