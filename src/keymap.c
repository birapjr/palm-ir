#include "palm_keymap.h"

#include <linux/input-event-codes.h>
#include <stddef.h>

enum { PALM_FN = 0x02 };

/* US 3169WW physical scan codes. The optional second column is the Linux Fn
 * layer. Unassigned Fn combinations keep their usual meaning. */
#define BASE(name) .base = KEY_##name, .label = #name
static const struct {
    const char *label;
    uint16_t base;
    uint16_t fn;
} keymap[128] = {
    [0x03] = {.label = "START", .base = KEY_ESC},
    [0x0d] = {BASE(TAB)},
    [0x0e] = {BASE(GRAVE), .fn = KEY_ESC},
    [0x11] = {BASE(LEFTALT)},
    [0x12] = {BASE(LEFTSHIFT)},
    [0x14] = {BASE(LEFTCTRL)},
    [0x15] = {BASE(Q)},
    [0x16] = {BASE(1), .fn = KEY_ESC},
    [0x1a] = {BASE(Z)},
    [0x1b] = {BASE(S)},
    [0x1c] = {BASE(A)},
    [0x1d] = {BASE(W)},
    [0x1e] = {BASE(2), .fn = KEY_F2},
    [0x1f] = {BASE(DELETE), .fn = KEY_INSERT},
    [0x21] = {BASE(C)},
    [0x22] = {BASE(X)},
    [0x23] = {BASE(D)},
    [0x24] = {BASE(E)},
    [0x25] = {BASE(4), .fn = KEY_F4},
    [0x26] = {BASE(3), .fn = KEY_F3},
    [0x28] = {BASE(UP), .fn = KEY_PAGEUP},
    [0x29] = {BASE(SPACE)},
    [0x2a] = {BASE(V)},
    [0x2b] = {BASE(F)},
    [0x2c] = {BASE(T)},
    [0x2d] = {BASE(R)},
    [0x2e] = {BASE(5), .fn = KEY_F5},
    [0x2f] = {BASE(RIGHT), .fn = KEY_END},
    [0x30] = {BASE(RIGHTALT)},
    [0x31] = {BASE(N)},
    [0x32] = {BASE(B)},
    [0x33] = {BASE(H)},
    [0x34] = {BASE(G)},
    [0x35] = {BASE(Y)},
    [0x36] = {BASE(6), .fn = KEY_F6},
    [0x3a] = {BASE(M)},
    [0x3b] = {BASE(J)},
    [0x3c] = {BASE(U)},
    [0x3d] = {BASE(7), .fn = KEY_F7},
    [0x3e] = {BASE(8), .fn = KEY_F8},
    [0x42] = {BASE(K)},
    [0x43] = {BASE(I)},
    [0x44] = {BASE(O)},
    [0x45] = {BASE(0), .fn = KEY_F10},
    [0x46] = {BASE(9), .fn = KEY_F9},
    [0x48] = {BASE(COMMA)},
    [0x49] = {BASE(DOT)},
    [0x4a] = {BASE(SLASH)},
    [0x4b] = {BASE(L)},
    [0x4c] = {BASE(SEMICOLON)},
    [0x4d] = {BASE(P)},
    [0x4e] = {BASE(MINUS), .fn = KEY_F11},
    [0x52] = {BASE(APOSTROPHE)},
    [0x54] = {BASE(LEFTBRACE)},
    [0x55] = {BASE(EQUAL), .fn = KEY_F12},
    [0x58] = {BASE(CAPSLOCK)},
    [0x59] = {BASE(RIGHTSHIFT)},
    [0x5a] = {BASE(ENTER)},
    [0x5b] = {BASE(RIGHTBRACE)},
    [0x5d] = {BASE(BACKSLASH)},
    [0x5e] = {BASE(LEFT), .fn = KEY_HOME},
    [0x60] = {BASE(DOWN), .fn = KEY_PAGEDOWN},
    [0x66] = {BASE(BACKSPACE), .fn = KEY_DELETE},
};

const char *palm_scan_name(uint8_t raw)
{
    unsigned int scan = raw & 0x7f;
    return scan == PALM_FN ? "FN" : keymap[scan].label;
}

int palm_supports_key(unsigned int code)
{
    if (code == KEY_RESERVED)
        return 0;
    for (size_t i = 0; i < sizeof(keymap) / sizeof(keymap[0]); ++i) {
        if (keymap[i].base == code || keymap[i].fn == code)
            return 1;
    }
    return 0;
}

int palm_translate(struct palm_keys *keys, uint8_t raw,
                   unsigned int *code, int *value)
{
    const uint8_t scan = raw & 0x7f;
    const bool pressed = (raw & 0x80) == 0;

    if (scan == PALM_FN) {
        keys->fn = pressed;
        return 0;
    }

    uint16_t target = keys->held[scan];
    if (pressed) {
        if (target != KEY_RESERVED)
            return 0;
        target = keys->fn && keymap[scan].fn ? keymap[scan].fn : keymap[scan].base;
    }
    if (target == KEY_RESERVED)
        return 0;

    keys->held[scan] = pressed ? target : KEY_RESERVED;
    /* Two physical keys may share one target (Delete and Fn+Backspace).
     * Only the first press and the last release change Linux's key state. */
    for (size_t i = 0; i < sizeof(keys->held) / sizeof(keys->held[0]); ++i) {
        if (i != scan && keys->held[i] == target)
            return 0;
    }
    *code = target;
    *value = pressed;
    return 1;
}
