#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "palm_uinput.h"
#include "palm_keymap.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

int palm_uinput_open(void)
{
    const struct uinput_setup device = {
        .id = { .bustype = BUS_VIRTUAL },
        .name = "Palm Universal Wireless Keyboard",
    };
    int fd = open("/dev/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT)
        fd = open("/dev/input/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;

    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_REP) < 0)
        goto failed;
    for (unsigned int code = 1; code < KEY_CNT; ++code) {
        if (palm_supports_key(code) && ioctl(fd, UI_SET_KEYBIT, code) < 0)
            goto failed;
    }
    if (ioctl(fd, UI_DEV_SETUP, &device) < 0 ||
        ioctl(fd, UI_DEV_CREATE) < 0)
        goto failed;
    return fd;

failed:
    {
        int saved_errno = errno;
        close(fd);
        errno = saved_errno;
    }
    return -1;
}

int palm_uinput_key(int fd, unsigned int code, int value)
{
    if (code >= KEY_CNT || !palm_supports_key(code) || value < 0 || value > 2) {
        errno = EINVAL;
        return -1;
    }
    const struct input_event events[] = {
        { .type = EV_KEY, .code = (__u16)code, .value = value },
        { .type = EV_SYN, .code = SYN_REPORT },
    };
    size_t index = 0;
    while (index < 2) {
        ssize_t bytes = write(fd, &events[index], (2 - index) * sizeof(*events));
        if (bytes < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (bytes == 0 || (size_t)bytes % sizeof(*events) != 0) {
            errno = EIO;
            return -1;
        }
        index += (size_t)bytes / sizeof(*events);
    }
    return 0;
}

void palm_uinput_close(int fd)
{
    if (fd >= 0) {
        ioctl(fd, UI_DEV_DESTROY);
        close(fd);
    }
}
