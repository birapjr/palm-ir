#include "ir_tty_keys.h"
#include "ir_text.h"

#include <stdbool.h>
#include <linux/input-event-codes.h>

enum state {
    IDLE, ESCAPE, CSI, SS3, DISCARD_CSI, LINUX_FKEY, MOUSE_BYTES,
    STRING_BODY, STRING_ESCAPE,
};

static int ascii_tap(unsigned char ch, unsigned int mods, ir_tty_tap tap, void *ctx)
{
    unsigned int code;
    switch (ch) {
    case 0: return tap(ctx, KEY_SPACE, mods | IR_TTY_CTRL);
    case '\r': case '\n': code = KEY_ENTER; break;
    case '\b': case 0x7f: code = KEY_BACKSPACE; break;
    case '\t': code = KEY_TAB; break;
    case ' ': code = KEY_SPACE; break;
    case 0x1c: return tap(ctx, KEY_BACKSLASH, mods | IR_TTY_CTRL);
    case 0x1d: return tap(ctx, KEY_RIGHTBRACE, mods | IR_TTY_CTRL);
    case 0x1e: return tap(ctx, KEY_6, mods | IR_TTY_CTRL);
    case 0x1f: return tap(ctx, KEY_MINUS, mods | IR_TTY_CTRL);
    default:
        if (ch >= 1 && ch <= 26) {
            mods |= IR_TTY_CTRL;
            ch = (unsigned char)('a' + ch - 1);
        }
        bool shift;
        if (!ir_text_lookup(ch, &code, &shift))
            return 0;
        if (shift)
            mods |= IR_TTY_SHIFT;
        break;
    }
    return tap(ctx, code, mods);
}

/* Two bounded decimal parameters, separated by an optional semicolon. */
static bool parameters(const struct ir_tty_keys *keys, unsigned int *first,
                       unsigned int *modifier)
{
    if (!keys->count) {
        *first = *modifier = 1;
        return true;
    }
    unsigned int values[2] = {0, 0};
    size_t index = 0;
    for (size_t i = 0; i < keys->count; ++i) {
        unsigned char ch = keys->params[i];
        if (ch == ';' && index == 0) {
            ++index;
        } else if (ch >= '0' && ch <= '9' && values[index] < 100) {
            values[index] = values[index] * 10 + (unsigned int)(ch - '0');
        } else {
            return false;
        }
    }
    *first = values[0] ? values[0] : 1;
    *modifier = index ? values[1] : 1;
    return *modifier >= 1 && *modifier <= 8;
}

static int sequence_tap(const struct ir_tty_keys *keys, unsigned char final,
                        ir_tty_tap tap, void *ctx)
{
    static const unsigned int tilde[] = {
        [1] = KEY_HOME, [2] = KEY_INSERT, [3] = KEY_DELETE, [4] = KEY_END,
        [5] = KEY_PAGEUP, [6] = KEY_PAGEDOWN, [7] = KEY_HOME, [8] = KEY_END,
        [11] = KEY_F1, [12] = KEY_F2, [13] = KEY_F3, [14] = KEY_F4,
        [15] = KEY_F5, [17] = KEY_F6, [18] = KEY_F7, [19] = KEY_F8,
        [20] = KEY_F9, [21] = KEY_F10, [23] = KEY_F11, [24] = KEY_F12,
    };
    unsigned int first, modifier;
    if (!parameters(keys, &first, &modifier))
        return 0;
    unsigned int bits = modifier - 1;
    unsigned int mods = 0;
    if (bits & 1) mods |= IR_TTY_SHIFT;
    if (bits & 2) mods |= IR_TTY_ALT;
    if (bits & 4) mods |= IR_TTY_CTRL;
    if (final == '~') {
        if (!keys->count || first >= sizeof(tilde) / sizeof(tilde[0]) || !tilde[first])
            return 0;
        return tap(ctx, tilde[first], mods);
    }
    if (first != 1)
        return 0;
    unsigned int code;
    switch (final) {
    case 'A': code = KEY_UP; break;
    case 'B': code = KEY_DOWN; break;
    case 'C': code = KEY_RIGHT; break;
    case 'D': code = KEY_LEFT; break;
    case 'H': code = KEY_HOME; break;
    case 'F': code = KEY_END; break;
    case 'P': code = KEY_F1; break;
    case 'Q': code = KEY_F2; break;
    case 'R': code = KEY_F3; break;
    case 'S': code = KEY_F4; break;
    case 'Z': code = KEY_TAB; mods |= IR_TTY_SHIFT; break;
    default: return 0;
    }
    return tap(ctx, code, mods);
}

int ir_tty_flush(struct ir_tty_keys *keys, ir_tty_tap tap, void *ctx)
{
    bool esc = keys->state == ESCAPE;
    *keys = (struct ir_tty_keys){0};
    return esc ? tap(ctx, KEY_ESC, 0) : 0;
}

int ir_tty_feed(struct ir_tty_keys *keys, unsigned char ch, ir_tty_tap tap, void *ctx)
{
    switch (keys->state) {
    case MOUSE_BYTES:
        if (--keys->remaining == 0)
            keys->state = IDLE;
        return 0;
    case STRING_BODY: case STRING_ESCAPE:
        if ((keys->state == STRING_ESCAPE && ch == '\\') || ch == '\a')
            keys->state = IDLE;
        else
            keys->state = ch == '\033' ? STRING_ESCAPE : STRING_BODY;
        return 0;
    case IDLE:
        if (ch != '\033')
            return ascii_tap(ch, 0, tap, ctx);
        keys->state = ESCAPE;
        return 0;
    case ESCAPE:
        if (ch == '\033')
            return tap(ctx, KEY_ESC, 0); /* Keep the second Esc pending. */
        keys->count = 0;
        if (ch == '[') {
            keys->state = CSI;
        } else if (ch == 'O') {
            keys->state = SS3;
        } else if (ch == ']' || ch == 'P' || ch == '_' || ch == '^' || ch == 'X') {
            keys->state = STRING_BODY;
        } else {
            keys->state = IDLE;
            return ascii_tap(ch, IR_TTY_ALT, tap, ctx);
        }
        return 0;
    default:
        break;
    }
    if (ch == '\033') {
        keys->state = ESCAPE;
        return 0;
    }
    if (keys->state == LINUX_FKEY) {
        keys->state = IDLE;
        if (ch >= 'A' && ch <= 'E')
            return tap(ctx, KEY_F1 + (unsigned int)(ch - 'A'), 0);
        return 0;
    }
    if (keys->state == CSI && !keys->count) {
        if (ch == '[') {
            keys->state = LINUX_FKEY;
            return 0;
        }
        if (ch == 'M') {
            keys->state = MOUSE_BYTES; /* Legacy X10 mouse: consume the binary payload. */
            keys->remaining = 3;
            return 0;
        }
    }
    if (ch >= 0x40 && ch <= 0x7e) {
        bool valid = keys->state != DISCARD_CSI;
        keys->state = IDLE;
        return valid ? sequence_tap(keys, ch, tap, ctx) : 0;
    }
    if (keys->state != DISCARD_CSI) {
        if (keys->count < sizeof(keys->params) && ((ch >= '0' && ch <= '9') || ch == ';'))
            keys->params[keys->count++] = ch;
        else
            keys->state = DISCARD_CSI;
    }
    return 0;
}
