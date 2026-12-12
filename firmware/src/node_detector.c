#include "node_detector.h"

void node_detector_reset(node_detector_t* det) {
    det->marker_streak = 0;
    det->branch_streak = 0;
    det->marker_present = false;
    det->wait_clear = true;
    det->approaching = false;
    det->approach_until_ms = 0;
    det->next_marker_sample_ms = 0;
}

void node_detector_cancel_approach(node_detector_t* det) {
    det->approaching = false;
    det->approach_until_ms = 0;
}

bool node_detector_marker_due(const node_detector_t* det, int64_t now) {
    return now >= det->next_marker_sample_ms;
}

void node_detector_marker_sample(node_detector_t* det, bool present, int64_t now) {
    det->next_marker_sample_ms = now + NODE_MARKER_SAMPLE_MS;

    if (present) {
        if (det->marker_streak < NODE_MARKER_RUNS) {
            det->marker_streak++;
        }
    } else {
        det->marker_streak = 0;
    }
    det->marker_present = det->marker_streak >= NODE_MARKER_RUNS;
}

bool node_detector_update(node_detector_t* det, int pattern, int64_t now, int approach_ms) {
    const bool branch = (pattern & NODE_PATTERN_CENTER) && (pattern & NODE_PATTERN_SIDES);

    // Fallback hanya dihitung setelah penanda/cabang keberangkatan hilang, agar
    // node yang sama tidak dilaporkan dua kali.
    if (branch && !det->wait_clear) {
        if (det->branch_streak < NODE_BRANCH_RUNS) {
            det->branch_streak++;
        }
    } else {
        det->branch_streak = 0;
    }

    if (det->wait_clear && !det->marker_present && !branch) {
        det->wait_clear = false;
    }

    if (det->wait_clear) {
        return false;
    }

    const bool node_detected = det->marker_present || (det->branch_streak >= NODE_BRANCH_RUNS);
    if (!node_detected) {
        return false;
    }

    if (!det->approaching) {
        // Approach hanya berarti jika masih ada garis untuk diikuti.
        if (approach_ms > 0 && pattern != 0) {
            det->approaching = true;
            det->approach_until_ms = now + approach_ms;
            return false;
        }
        return true;
    }
    return now >= det->approach_until_ms;
}
