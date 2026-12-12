#include "line_follow.h"

// Error garis berbobot dari posisi sensor aktif.
// @return error -1..1 (posisi sensor -2..+2, dinormalisasi dengan 2).
static float line_error(const int line[SENSORS_LINE_COUNT], float fallback) {
    static const int weight[SENSORS_LINE_COUNT] = {-2, 0, 2};
    int sum = 0;
    int count = 0;

    for (int i = 0; i < SENSORS_LINE_COUNT; i++) {
        if (line[i]) {
            sum += weight[i];
            count++;
        }
    }
    if (count == 0) {
        return fallback;
    }
    return ((float)sum / (float)count) / 2.0f;
}

// Output kemudi PID diferensial.
static int line_steer(float error, float previous_error) {
    return (int)(LINE_PID_KP * error + LINE_PID_KD * (error - previous_error));
}

void line_follower_reset(line_follower_t* follower) {
    follower->last_error = 0.0f;
    follower->lost_since_ms = -1;
}

int line_pattern(const int line[SENSORS_LINE_COUNT]) {
    int pattern = 0;
    for (int i = 0; i < SENSORS_LINE_COUNT; i++) {
        pattern |= (line[i] & 1) << i;
    }
    return pattern;
}

void line_follower_step(line_follower_t* follower, const int line[SENSORS_LINE_COUNT], int* left_duty,
                        int* right_duty) {
    const float error = line_error(line, follower->last_error);
    const int steer = line_steer(error, follower->last_error);
    follower->last_error = error;

    *left_duty = LINE_PID_BASE_SPEED - steer;
    *right_duty = LINE_PID_BASE_SPEED + steer;
}

bool line_follower_line_lost(line_follower_t* follower, bool line_present, int64_t now, int64_t limit_ms) {
    if (line_present) {
        follower->lost_since_ms = -1;
        return false;
    }
    if (follower->lost_since_ms < 0) {
        follower->lost_since_ms = now;
        return false;
    }
    return now - follower->lost_since_ms > limit_ms;
}
