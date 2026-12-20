#ifndef IR_TTY_KEYS_H
#define IR_TTY_KEYS_H

#include <stddef.h>

enum { IR_TTY_SHIFT = 1u, IR_TTY_CTRL = 2u, IR_TTY_ALT = 4u };

typedef int (*ir_tty_tap)(void *ctx, unsigned int code, unsigned int modifiers);

/* Zero-initialize for each SSH input stream. */
struct ir_tty_keys {
    unsigned int state;
    unsigned int remaining;
    size_t count;
    unsigned char params[16];
};

int ir_tty_feed(struct ir_tty_keys *keys, unsigned char byte, ir_tty_tap tap, void *ctx);
/* Call after an inter-byte timeout. Only a lone Escape produces a tap. */
int ir_tty_flush(struct ir_tty_keys *keys, ir_tty_tap tap, void *ctx);

#endif
