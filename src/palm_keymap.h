#ifndef PALM_KEYMAP_H
#define PALM_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>

/* Zero-initialize for each receiver. A held key retains its press-time mapping. */
struct palm_keys {
    uint16_t held[128];
    bool fn;
};

/* Physical US key label, or NULL for an unassigned scan code. */
const char *palm_scan_name(uint8_t raw);
int palm_supports_key(unsigned int code);

/* Return 1 and set code/value for a Linux EV_KEY transition, or 0 to ignore. */
int palm_translate(struct palm_keys *keys, uint8_t raw,
                   unsigned int *code, int *value);

#endif
