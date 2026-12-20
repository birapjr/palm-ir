#include "ir_keys.h"
#include "ir_decode.h"

#include <errno.h>
#include <string.h>

enum {
    FN_SCAN = 0x02, UP_SCAN = 0x28, V_SCAN = 0x2a,
    RIGHT_ALT_SCAN = 0x30, B_SCAN = 0x32, RELEASE = 0x80
};

static bool held(const struct ir_keys *keys, unsigned int scan)
{
    return scan == FN_SCAN ? keys->map.fn : keys->map.held[scan] != 0;
}

bool ir_keys_active(const struct ir_keys *keys)
{
    for (unsigned int scan = 0; scan < RELEASE; ++scan)
        if (held(keys, scan) || keys->pending[scan])
            return true;
    return false;
}

static int transition(struct ir_keys *keys, uint8_t raw, ir_emit emit, void *ctx)
{
    unsigned int code;
    int value;
    if (palm_translate(&keys->map, raw, &code, &value))
        return emit(ctx, code, value);
    return 0;
}

int ir_keys_reset(struct ir_keys *keys, ir_emit emit, void *ctx)
{
    int error = 0;
    memset(keys->pending, 0, sizeof(keys->pending));
    for (unsigned int scan = 0; scan < RELEASE; ++scan) {
        if (held(keys, scan) && transition(keys, scan | RELEASE, emit, ctx) < 0 && !error)
            error = errno;
    }
    if (error) {
        errno = error;
        return -1;
    }
    return 0;
}

int ir_keys_feed(struct ir_keys *keys, const uint8_t masks[256], ir_emit emit, void *ctx)
{
    unsigned int presses = 0, releases = 0, held_releases = 0, pairs = 0;
    uint8_t press = 0, release = 0, pair = 0, reference = 0;
    unsigned int reference_pairs = 0;
    bool duplicate_possible = false;
    for (unsigned int scan = 0; scan < RELEASE; ++scan) {
        if (!palm_scan_name(scan))
            continue;
        if (masks[scan]) {
            ++presses;
            press = scan;
            duplicate_possible |= held(keys, scan);
        }
        if (masks[scan | RELEASE]) {
            ++releases;
            if (held(keys, scan)) {
                ++held_releases;
                release = scan | RELEASE;
            }
            if (keys->pending[scan]) {
                ++pairs;
                pair = scan;
                if (keys->pending[scan] & masks[scan | RELEASE] & IR_CAPTURE_PAIR) {
                    ++reference_pairs;
                    reference = scan;
                }
            }
        }
    }
    /* A measured press and its adjacent release can select a labelled tap
     * among model predictions. A release of a held key still competes. */
    if (reference_pairs == 1) {
        pairs = 1;
        pair = reference;
    } else if (pairs == 1 && !(masks[pair | RELEASE] & IR_LEARNED)) {
        /* A model-only Up or Right Alt release can follow a recorded V or B
         * press. Require the measured pair above to resolve that overlap. */
        bool ambiguous_up = pair == UP_SCAN && (keys->pending[V_SCAN] & IR_CAPTURE_PAIR);
        bool ambiguous_alt = pair == RIGHT_ALT_SCAN && (keys->pending[B_SCAN] & IR_CAPTURE_PAIR);
        if (ambiguous_up || ambiguous_alt)
            pairs = 0;
    }
    bool same_model = ir_models_compatible(keys->pending[pair], masks[pair | RELEASE]);
    memset(keys->pending, 0, sizeof(keys->pending));
    if (presses == 0) {
        if (held_releases == 1 && pairs == 0)
            return transition(keys, release, emit, ctx) < 0 ? -1 : 1;
        if (held_releases == 0 && pairs == 1 && same_model) {
            if (transition(keys, pair, emit, ctx) < 0)
                return -1;
            return transition(keys, pair | RELEASE, emit, ctx) < 0 ? -1 : 1;
        }
    } else if (releases == 0) {
        if (presses == 1 && (!(masks[press] & IR_CAPTURE_PAIR) || (masks[press] & IR_LEARNED)))
            return transition(keys, press, emit, ctx) < 0 ? -1 : 1;
        if (!duplicate_possible) {
            memcpy(keys->pending, masks, sizeof(keys->pending));
            return 1;
        }
    }
    return 0;
}
