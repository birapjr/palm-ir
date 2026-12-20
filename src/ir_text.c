#include "ir_text.h"

#include <linux/input-event-codes.h>
#include <stdio.h>

/* Character pairs for the Palm's physical US layout. */
static const char symbols[][3] = {
    [KEY_A] = "aA", [KEY_B] = "bB", [KEY_C] = "cC", [KEY_D] = "dD",
    [KEY_E] = "eE", [KEY_F] = "fF", [KEY_G] = "gG", [KEY_H] = "hH",
    [KEY_I] = "iI", [KEY_J] = "jJ", [KEY_K] = "kK", [KEY_L] = "lL",
    [KEY_M] = "mM", [KEY_N] = "nN", [KEY_O] = "oO", [KEY_P] = "pP",
    [KEY_Q] = "qQ", [KEY_R] = "rR", [KEY_S] = "sS", [KEY_T] = "tT",
    [KEY_U] = "uU", [KEY_V] = "vV", [KEY_W] = "wW", [KEY_X] = "xX",
    [KEY_Y] = "yY", [KEY_Z] = "zZ",
    [KEY_1] = "1!", [KEY_2] = "2@", [KEY_3] = "3#", [KEY_4] = "4$",
    [KEY_5] = "5%", [KEY_6] = "6^", [KEY_7] = "7&", [KEY_8] = "8*",
    [KEY_9] = "9(", [KEY_0] = "0)", [KEY_MINUS] = "-_", [KEY_EQUAL] = "=+",
    [KEY_APOSTROPHE] = "'\"", [KEY_SEMICOLON] = ";:", [KEY_GRAVE] = "\x60~",
    [KEY_LEFTBRACE] = "[{", [KEY_RIGHTBRACE] = "]}", [KEY_BACKSLASH] = "\\|",
    [KEY_COMMA] = ",<", [KEY_DOT] = ".>", [KEY_SLASH] = "/?", [KEY_SPACE] = "  ",
    [KEY_ENTER] = "\n\n", [KEY_BACKSPACE] = "\177\177", [KEY_TAB] = "\t\t",
    [KEY_ESC] = "\033\033",
};

bool ir_text_lookup(unsigned char ch, unsigned int *code, bool *shift)
{
    if (ch < ' ' || ch > '~')
        return false;
    for (unsigned int i = 0; i < sizeof(symbols) / sizeof(symbols[0]); ++i) {
        if (symbols[i][0] == ch || symbols[i][1] == ch) {
            *code = i;
            *shift = symbols[i][0] != ch;
            return true;
        }
    }
    return false;
}

enum {
    LSHIFT = 1u, RSHIFT = 2u, LCTRL = 4u, RCTRL = 8u,
    LALT = 16u, RALT = 32u, LMETA = 64u, RMETA = 128u,
};

static const unsigned char modifiers[] = {
    [KEY_LEFTSHIFT] = LSHIFT, [KEY_RIGHTSHIFT] = RSHIFT,
    [KEY_LEFTCTRL] = LCTRL, [KEY_RIGHTCTRL] = RCTRL,
    [KEY_LEFTALT] = LALT, [KEY_RIGHTALT] = RALT,
    [KEY_LEFTMETA] = LMETA, [KEY_RIGHTMETA] = RMETA,
};

unsigned int ir_text_altgr_symbol(const struct ir_text *text, unsigned int code)
{
    /* Direct Alt Gr combinations in the palmOne Universal Wireless Keyboard
     * User Guide, pp. 21–22. The printed symbols have fixed case. */
    static const unsigned short codepoints[] = {
        [KEY_B] = 0x00f1, [KEY_C] = 0x03b2, [KEY_E] = 0x20ac,
        [KEY_M] = 0x00bf, [KEY_N] = 0x00d1, [KEY_P] = 0x00a3,
        [KEY_V] = 0x00a1, [KEY_X] = 0x00e7, [KEY_Y] = 0x00a5,
        [KEY_Z] = 0x00b5,
    };
    if (text->modifiers != RALT || code >= sizeof(codepoints) / sizeof(codepoints[0]))
        return 0;
    return codepoints[code];
}

/* VT cursor and function keys. F1 through F4 use SS3 when unmodified. */
static const struct {
    unsigned int number;
    char final;
} sequences[] = {
    [KEY_UP] = {0, 'A'}, [KEY_DOWN] = {0, 'B'}, [KEY_RIGHT] = {0, 'C'},
    [KEY_LEFT] = {0, 'D'}, [KEY_HOME] = {0, 'H'}, [KEY_END] = {0, 'F'},
    [KEY_INSERT] = {2, '~'}, [KEY_DELETE] = {3, '~'}, [KEY_PAGEUP] = {5, '~'},
    [KEY_PAGEDOWN] = {6, '~'}, [KEY_F1] = {0, 'P'}, [KEY_F2] = {0, 'Q'},
    [KEY_F3] = {0, 'R'}, [KEY_F4] = {0, 'S'}, [KEY_F5] = {15, '~'},
    [KEY_F6] = {17, '~'}, [KEY_F7] = {18, '~'}, [KEY_F8] = {19, '~'},
    [KEY_F9] = {20, '~'}, [KEY_F10] = {21, '~'}, [KEY_F11] = {23, '~'},
    [KEY_F12] = {24, '~'},
};

static size_t vt_sequence(unsigned int code, unsigned int modifier,
                          unsigned char bytes[IR_TEXT_MAX])
{
    unsigned int number = sequences[code].number;
    char final = sequences[code].final;
    if (modifier > 1)
        return (size_t)snprintf((char *)bytes, IR_TEXT_MAX, "\033[%u;%u%c",
                                number ? number : 1, modifier, final);
    if (number)
        return (size_t)snprintf((char *)bytes, IR_TEXT_MAX, "\033[%u%c", number, final);
    bytes[0] = '\033';
    bytes[1] = (code >= KEY_F1 && code <= KEY_F4) ? 'O' : '[';
    bytes[2] = (unsigned char)final;
    return 3;
}

static unsigned char control_char(unsigned char ch)
{
    if ((ch >= 'a' && ch <= 'z') || (ch >= '@' && ch <= '_'))
        return ch & 0x1f;
    switch (ch) {
    case ' ': case '2': case 0x60: return 0;
    case '3': return 0x1b;
    case '4': return 0x1c;
    case '5': return 0x1d;
    case '6': return 0x1e;
    case '7': case '-': case '/': return 0x1f;
    case '8': case '?': return 0x7f;
    case 0x7f: return 0x08; /* Ctrl+Backspace */
    default: return ch;
    }
}

size_t ir_text_key(struct ir_text *text, unsigned int code, int value,
                   unsigned char bytes[IR_TEXT_MAX])
{
    if (value < 0 || value > 2)
        return 0;
    if (code < sizeof(modifiers) && modifiers[code]) {
        unsigned int flag = modifiers[code];
        if (value)
            text->modifiers |= flag;
        else
            text->modifiers &= ~flag;
        return 0;
    }
    if (code == KEY_CAPSLOCK && value == 1)
        text->caps_lock = !text->caps_lock;
    if (!value)
        return 0;

    unsigned int symbol = ir_text_altgr_symbol(text, code);
    if (symbol) {
        /* The Palm symbols above all have two- or three-byte UTF-8 encodings. */
        size_t i = 0;
        if (symbol >= 0x800) {
            bytes[i++] = 0xe0 | (symbol >> 12);
            bytes[i++] = 0x80 | ((symbol >> 6) & 0x3f);
        } else {
            bytes[i++] = 0xc0 | (symbol >> 6);
        }
        bytes[i++] = 0x80 | (symbol & 0x3f);
        return i;
    }

    bool shift = (text->modifiers & (LSHIFT | RSHIFT)) != 0;
    bool ctrl = (text->modifiers & (LCTRL | RCTRL)) != 0;
    bool alt = (text->modifiers & (LALT | RALT | LMETA | RMETA)) != 0;
    unsigned int modifier = 1 + shift + 2 * alt + 4 * ctrl;
    if (code < sizeof(sequences) / sizeof(sequences[0]) && sequences[code].final)
        return vt_sequence(code, modifier, bytes);
    if (code == KEY_TAB && shift) {
        if (modifier != 2)
            return (size_t)snprintf((char *)bytes, IR_TEXT_MAX, "\033[1;%uZ", modifier);
        bytes[0] = '\033';
        bytes[1] = '[';
        bytes[2] = 'Z';
        return 3;
    }
    if (code >= sizeof(symbols) / sizeof(symbols[0]) || !symbols[code][0])
        return 0;
    unsigned char base = (unsigned char)symbols[code][0];
    if (text->caps_lock && base >= 'a' && base <= 'z')
        shift = !shift;
    unsigned char ch = (unsigned char)symbols[code][shift];
    size_t i = 0;
    if (alt)
        bytes[i++] = '\033';
    bytes[i++] = ctrl ? control_char(ch) : ch;
    return i;
}
