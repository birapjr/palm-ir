#ifndef IR_DECODE_H
#define IR_DECODE_H

#include "lirc_capture.h"

#include <stdint.h>

enum {
    IR_RUN_TWO = 1u, IR_RUN_THREE = 2u, IR_JOINED_RUNS = 4u,
    IR_LEARNED = 8u, IR_CAPTURE_PAIR = 16u, IR_MIXED_RUNS = 32u
};

/* Indexed by the raw Palm byte, including its press/release bit. Bits 0 and 1
 * require runs of two and three consecutive flashes, respectively. Bit 2
 * starts a mark after two flashes and allows a one-slot gap within that mark.
 * IR_CAPTURE_PAIR marks one half of a labelled reference tap. The key-state
 * decoder confirms it with the matching half before emitting a tap.
 * If these models give no candidates, IR_MIXED_RUNS permits individual
 * one-slot gaps to be bridged when their measured width requires it. This
 * fallback reports a byte only when it is unique across all 256 scan bytes.
 * Return the number of distinct matching bytes. */
unsigned int ir_candidates(const struct ir_burst *burst, uint8_t masks[256]);

/* A width-selected frame can pair with a conventional two-flash frame. */
bool ir_models_compatible(uint8_t down, uint8_t up);

#endif
