#ifndef IR_TEXT_H
#define IR_TEXT_H

#include <stdbool.h>
#include <stddef.h>

enum { IR_TEXT_MAX = 16 };

struct ir_text {
    unsigned int modifiers;
    bool caps_lock;
};

/* Find the US key and Shift state that produce one printable ASCII byte. */
bool ir_text_lookup(unsigned char ch, unsigned int *code, bool *shift);

/* Unicode code point for a Palm US AltGr symbol with the current modifiers,
 * or zero when the key keeps its usual terminal or keyboard behavior. */
unsigned int ir_text_altgr_symbol(const struct ir_text *text, unsigned int code);

/* Zero-initialize once per output stream. Return the number of bytes to write,
 * including an actual NUL byte for Ctrl+Space. A release only updates state. */
size_t ir_text_key(struct ir_text *text, unsigned int code, int value,
                   unsigned char bytes[IR_TEXT_MAX]);

#endif
