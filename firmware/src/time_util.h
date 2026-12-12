#ifndef SRC_TIME_UTIL_H
#define SRC_TIME_UTIL_H

#include "esp_timer.h"
#include <stdint.h>

// Waktu monotonik sejak boot dalam milidetik.
static inline int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

#endif
