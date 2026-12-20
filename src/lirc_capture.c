#define _POSIX_C_SOURCE 200809L
#include "lirc_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/lirc.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* First and last pulse starts are 46 bit periods apart (at most 4968 us).
 * A 5 ms space must therefore separate frames, even before a LIRC timeout. */
enum { PALM_FRAME_GAP_US = 5000 };

int ir_open(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;

    uint32_t features, mode = LIRC_MODE_MODE2, enabled = 1;
    if (ioctl(fd, LIRC_GET_FEATURES, &features) == 0) {
        if (!(features & LIRC_CAN_REC_MODE2))
            errno = ENOTSUP;
        else if (ioctl(fd, LIRC_SET_REC_MODE, &mode) == 0 &&
                 ioctl(fd, LIRC_SET_REC_TIMEOUT_REPORTS, &enabled) == 0)
            return fd;
    }

    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int ir_feed_word(struct ir_capture *state, uint32_t word, struct ir_burst *out)
{
    struct ir_burst *burst = &state->pending;
    const uint32_t type = LIRC_MODE2(word);
    const uint32_t us = LIRC_VALUE(word);
    if (type == LIRC_MODE2_TIMEOUT || (type == LIRC_MODE2_SPACE && us >= PALM_FRAME_GAP_US)) {
        bool complete = !state->discard && burst->count % 2 == 1;
        if (complete)
            *out = *burst;
        state->discard = false;
        burst->count = 0;
        return complete;
    }
    if (state->discard || type == LIRC_MODE2_FREQUENCY)
        return 0;
    if (type == LIRC_MODE2_SPACE && burst->count == 0)
        return 0;

    /* Overflow, missed edges and overlong sequences invalidate the entire
     * burst. Resynchronize only at the next measured gap or timeout. */
    uint32_t expected = burst->count % 2 == 0 ? LIRC_MODE2_PULSE : LIRC_MODE2_SPACE;
    if (type != expected || us == 0 || burst->count == IR_MAX_TIMINGS)
        state->discard = true;
    else
        burst->us[burst->count++] = us;
    return 0;
}

int64_t ir_now_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
        return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int ir_next(int fd, struct ir_capture *state, struct ir_burst *out, int wait_ms)
{
    int64_t deadline = 0;
    if (wait_ms > 0) {
        int64_t start = ir_now_ms();
        if (start < 0)
            return -1;
        deadline = start + wait_ms;
    }

    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    for (;;) {
        int remaining = wait_ms;
        if (wait_ms > 0) {
            int64_t now = ir_now_ms();
            if (now < 0)
                return -1;
            if (now >= deadline)
                return 0;
            remaining = (int)(deadline - now);
        }
        int ready = poll(&pfd, 1, remaining);
        if (ready <= 0)
            return ready;
        if (!(pfd.revents & POLLIN)) {
            errno = (pfd.revents & POLLNVAL) ? EBADF : ENODEV;
            return -1;
        }

        /* Read one word so a successful return leaves the next burst queued. */
        uint32_t word;
        ssize_t size = read(fd, &word, sizeof(word));
        if (size < 0) {
            if (errno == EAGAIN)
                continue;
            return -1;
        }
        if (size != sizeof(word)) {
            errno = size == 0 ? ENODEV : EIO;
            return -1;
        }
        if (ir_feed_word(state, word, out))
            return 1;
    }
}
