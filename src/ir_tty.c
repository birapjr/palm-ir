#define _POSIX_C_SOURCE 200809L
#include "ir_tty.h"
#include "lirc_capture.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

enum { ESCAPE_WAIT_MS = 60 };

/* A job that loses the foreground while exiting must still restore the tty. */
static int set_attributes(int fd, const struct termios *attributes)
{
    sigset_t blocked, previous;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGTTOU);
    if (sigprocmask(SIG_BLOCK, &blocked, &previous) < 0)
        return -1;
    int rc;
    do {
        rc = tcsetattr(fd, TCSANOW, attributes);
    } while (rc < 0 && errno == EINTR);
    int saved = errno;
    if (sigprocmask(SIG_SETMASK, &previous, NULL) < 0)
        return -1;
    errno = saved;
    return rc;
}

int ir_tty_open(struct ir_tty *tty, int fd)
{
    if (tty->active) {
        errno = EBUSY;
        return -1;
    }
    if (tcgetattr(fd, &tty->saved) < 0)
        return -1;
    pid_t foreground = tcgetpgrp(fd);
    if (foreground > 0 && foreground != getpgrp()) {
        errno = EBUSY;
        return -1;
    }
    struct termios mode = tty->saved;
    mode.c_iflag &= ~(ICRNL | IGNCR | INLCR | ISTRIP | IXON | IXOFF | PARMRK);
    mode.c_lflag &= ~(ICANON | ECHO | ECHONL | IEXTEN);
    mode.c_lflag |= ISIG;
    mode.c_cc[VINTR] = 3;
    mode.c_cc[VQUIT] = _POSIX_VDISABLE;
    mode.c_cc[VSUSP] = _POSIX_VDISABLE;
    /* With zero VMIN and VTIME, read won't block if readiness disappears. */
    mode.c_cc[VMIN] = 0;
    mode.c_cc[VTIME] = 0;
    if (set_attributes(fd, &mode) < 0)
        return -1;
    tty->fd = fd;
    tty->keys = (struct ir_tty_keys){0};
    tty->active = true;
    return 0;
}

int ir_tty_read(struct ir_tty *tty, ir_tty_tap tap, void *ctx)
{
    struct pollfd input = { .fd = tty->fd, .events = POLLIN };
    if (poll(&input, 1, 0) < 0)
        return -1;
    if (tty->keys.state) {
        int64_t now = ir_now_ms();
        if (now < 0)
            return -1;
        if (now >= tty->deadline && ir_tty_flush(&tty->keys, tap, ctx) < 0)
            return -1;
    }
    if (input.revents & POLLIN) {
        unsigned char bytes[128];
        ssize_t size = read(tty->fd, bytes, sizeof(bytes));
        if (size < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
            return -1;
        for (ssize_t i = 0; i < size; ++i)
            if (ir_tty_feed(&tty->keys, bytes[i], tap, ctx) < 0)
                return -1;
        if (size > 0) {
            if (tty->keys.state) {
                int64_t now = ir_now_ms();
                if (now < 0)
                    return -1;
                tty->deadline = now + ESCAPE_WAIT_MS;
            }
            return 0;
        }
    }
    if (input.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        errno = input.revents & POLLNVAL ? EBADF : EPIPE;
        return -1;
    }
    return 0;
}

int ir_tty_close(struct ir_tty *tty)
{
    if (!tty->active)
        return 0;
    if (set_attributes(tty->fd, &tty->saved) < 0)
        return -1;
    tty->active = false;
    return 0;
}
