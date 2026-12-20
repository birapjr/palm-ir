#include "palm_keymap.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>

/* A zero expected code means this input should change no Linux key. */
static void check(struct palm_keys *keys, uint8_t raw, unsigned int expected)
{
    unsigned int code;
    int value;
    int mapped = palm_translate(keys, raw, &code, &value);
    if ((mapped != (expected != 0)) ||
        (mapped && (code != expected || value != !(raw & 0x80) ||
                    !palm_supports_key(code)))) {
        fprintf(stderr, "Unexpected translation for byte 0x%02x\n", (unsigned)raw);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    struct palm_keys keys = {0};
    check(&keys, 0x9c, 0); /* Release while the receiver was starting. */
    check(&keys, 0x12, KEY_LEFTSHIFT);
    check(&keys, 0x1c, KEY_A);
    check(&keys, 0x1c, 0); /* Linux handles auto-repeat. */
    check(&keys, 0x9c, KEY_A);
    check(&keys, 0x92, KEY_LEFTSHIFT);

    check(&keys, 0x03, KEY_ESC); /* Start. */
    check(&keys, 0x03, 0);
    check(&keys, 0x83, KEY_ESC);

    check(&keys, 0x02, 0); /* Fn + 1, release Fn first. */
    check(&keys, 0x16, KEY_ESC);
    check(&keys, 0x82, 0);
    check(&keys, 0x96, KEY_ESC);

    check(&keys, 0x02, 0);
    check(&keys, 0x16, KEY_ESC);
    check(&keys, 0x96, KEY_ESC);
    check(&keys, 0x0e, KEY_ESC); /* Fn + grave is also Escape. */
    check(&keys, 0x8e, KEY_ESC);
    check(&keys, 0x82, 0);

    /* Start and Fn+1 share Escape until both physical keys are released. */
    check(&keys, 0x03, KEY_ESC);
    check(&keys, 0x02, 0);
    check(&keys, 0x16, 0);
    check(&keys, 0x83, 0);
    check(&keys, 0x82, 0);
    check(&keys, 0x96, KEY_ESC);

    check(&keys, 0x16, KEY_1);
    check(&keys, 0x02, 0);
    check(&keys, 0x96, KEY_1);
    check(&keys, 0x82, 0);
    check(&keys, 0x7f, 0);
    check(&keys, 0xff, 0);

    check(&keys, 0x1f, KEY_DELETE);
    check(&keys, 0x02, 0);
    check(&keys, 0x66, 0); /* Fn + Backspace shares the held Delete. */
    check(&keys, 0x9f, 0);
    check(&keys, 0x82, 0);
    check(&keys, 0xe6, KEY_DELETE);

    /* udev checks the first row of Linux key bits to tag a full keyboard. */
    for (unsigned int code = KEY_ESC; code <= KEY_S; ++code) {
        if (!palm_supports_key(code)) {
            fprintf(stderr, "Missing keyboard capability %u\n", code);
            return EXIT_FAILURE;
        }
    }

    puts("Palm key mapping tests passed");
    return EXIT_SUCCESS;
}
