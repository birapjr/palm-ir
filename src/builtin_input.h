#ifndef BUILTIN_INPUT_H
#define BUILTIN_INPUT_H

#include <linux/input-event-codes.h>
#include <stddef.h>
#include <stdint.h>

/* Find the Cardputer keyboard, or verify an explicit evdev path. Close the
 * returned fd with close(). Failures return -1 with errno set. */
int palm_builtin_open(const char *explicit_path);

/* Report one press and release on a supported key. ENOTSUP means the key is
 * absent from the device, EBUSY means the key is already held down. */
int palm_builtin_tap(int fd, unsigned int code);

/* Optical Linux code to actual built-in key. Entries stay zero for keys
 * already down on the physical keyboard when their optical press arrives. */
struct palm_builtin_keys {
    uint16_t target[KEY_CNT];
};

int palm_builtin_key(int fd, struct palm_builtin_keys *owned, unsigned int code, int value);
/* Use a separate ownership table for SSH taps so a chord cannot release a
 * modifier that the Palm or the physical Cardputer keyboard is holding. */
int palm_builtin_chord(int fd, struct palm_builtin_keys *owned, unsigned int code,
                       const unsigned int *modifiers, size_t count);
int palm_builtin_release_all(int fd, struct palm_builtin_keys *owned);

#endif
