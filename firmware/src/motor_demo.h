#ifndef SRC_MOTOR_DEMO_H
#define SRC_MOTOR_DEMO_H

#ifdef ADAM_MOTOR_DEMO

// Console motor interaktif lewat UART0 (monitor serial). Fungsi ini memblokir
// selamanya; motor tetap diam sampai perintah diterima.
void motor_demo_run(void);

#endif

#endif
