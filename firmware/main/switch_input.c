#include "switch_input.h"

enum { DEBOUNCE_MS = 35, RESET_WINDOW_MS = 8000, RESET_FLIPS = 10 };

switch_event_t switch_input_update(switch_input_t *input, bool level,
                                   int64_t now_ms, bool count_reset_gesture)
{
    if (level != input->raw_level) {
        input->raw_level = level;
        input->changed_at_ms = now_ms;
    }
    if (input->stable_level == level ||
        now_ms - input->changed_at_ms < DEBOUNCE_MS) {
        return SWITCH_UNCHANGED;
    }

    input->stable_level = level;
    if (!count_reset_gesture) {
        return SWITCH_FLIPPED;
    }

    if (input->flips == 0 || now_ms - input->first_flip_ms > RESET_WINDOW_MS) {
        input->flips = 0;
        input->first_flip_ms = now_ms;
    }
    if (++input->flips == RESET_FLIPS) {
        input->flips = 0;
        return SWITCH_RESET_REQUESTED;
    }
    return SWITCH_FLIPPED;
}
