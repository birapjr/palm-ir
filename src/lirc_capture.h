#ifndef LIRC_CAPTURE_H
#define LIRC_CAPTURE_H

#include <stdbool.h>
#include <stdint.h>

enum { IR_MAX_TIMINGS = 127 };

struct ir_burst {
    unsigned int count;
    uint32_t us[IR_MAX_TIMINGS]; /* Pulse, space, ..., pulse in microseconds. */
};

/* Zero-initialize for each new receiver fd. */
struct ir_capture {
    struct ir_burst pending;
    bool discard;
};

int ir_open(const char *path);
int64_t ir_now_ms(void);

/* Feed one Linux LIRC_MODE2 word. Return 1 when a complete burst is ready. */
int ir_feed_word(struct ir_capture *state, uint32_t word, struct ir_burst *out);

/* Return 1 for a complete burst, 0 when wait_ms elapses, or -1 with errno.
 * Negative waits have no deadline. EINTR and timeouts preserve partial input. */
int ir_next(int fd, struct ir_capture *state, struct ir_burst *out, int wait_ms);

#endif
