#ifndef IR_TTY_H
#define IR_TTY_H

#include "ir_tty_keys.h"

#include <stdbool.h>
#include <stdint.h>
#include <termios.h>

/* Zero-initialize before the first open. */
struct ir_tty {
    bool active;
    int fd;
    struct termios saved;
    struct ir_tty_keys keys;
    int64_t deadline;
};

int ir_tty_open(struct ir_tty *tty, int fd);
/* Poll one batch of input and expire incomplete key sequences. Returns 0 on
 * success, -1 with errno on failure, including EPIPE on an SSH disconnect. */
int ir_tty_read(struct ir_tty *tty, ir_tty_tap tap, void *ctx);
int ir_tty_close(struct ir_tty *tty);

#endif
