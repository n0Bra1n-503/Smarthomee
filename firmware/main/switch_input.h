#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool raw_level;
    bool stable_level;
    int64_t changed_at_ms;
    int64_t first_flip_ms;
    unsigned int flips;
} switch_input_t;

typedef enum {
    SWITCH_UNCHANGED,
    SWITCH_FLIPPED,
    SWITCH_RESET_REQUESTED,
} switch_event_t;

switch_event_t switch_input_update(switch_input_t *input, bool level,
                                   int64_t now_ms, bool count_reset_gesture);
