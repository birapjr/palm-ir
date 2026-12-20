#ifndef IR_KEYS_H
#define IR_KEYS_H

#include "palm_keymap.h"

/* Zero-initialize per receiver. A pending ambiguous press never holds a Linux key. */
struct ir_keys {
    struct palm_keys map;
    uint8_t pending[128];
};

typedef int (*ir_emit)(void *ctx, unsigned int code, int value);

/* Nonzero mask entries identify plausible raw bytes for this burst. Return 1
 * for accepted keyboard activity (including repeats and pending makes), 0
 * for ignored input, or -1 on output error. */
int ir_keys_feed(struct ir_keys *keys, const uint8_t masks[256], ir_emit emit, void *ctx);
bool ir_keys_active(const struct ir_keys *keys);
/* Attempt all releases, even after an output error. */
int ir_keys_reset(struct ir_keys *keys, ir_emit emit, void *ctx);

#endif
