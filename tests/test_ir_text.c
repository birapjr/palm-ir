#include "ir_text.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(struct ir_text *text, unsigned int code, int value,
                  const char *want, size_t count)
{
    unsigned char bytes[IR_TEXT_MAX];
    size_t len = ir_text_key(text, code, value, bytes);
    if (len != count || memcmp(bytes, want, count) != 0) {
        fprintf(stderr, "ir_text: incorrect bytes for EV_KEY %u value %d\n", code, value);
        exit(EXIT_FAILURE);
    }
}

#define EXPECT(key, value, literal) check(&text, KEY_##key, value, literal, sizeof(literal) - 1)

int main(void)
{
    struct ir_text text = {0};
    static const unsigned int printable[] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K,
        KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V,
        KEY_W, KEY_X, KEY_Y, KEY_Z, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7,
        KEY_8, KEY_9, KEY_0, KEY_MINUS, KEY_EQUAL, KEY_LEFTBRACE, KEY_RIGHTBRACE,
        KEY_BACKSLASH, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_COMMA, KEY_DOT,
        KEY_SLASH, KEY_SPACE,
    };
    const char *rows[] = { "abcdefghijklmnopqrstuvwxyz1234567890-=[]\\;'\x60,./ ",
                           "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()_+{}|:\"~<>? " };
    for (unsigned int shift = 0; shift <= 1; ++shift) {
        check(&text, KEY_LEFTSHIFT, (int)shift, "", 0);
        for (size_t i = 0; i < sizeof(printable) / sizeof(printable[0]); ++i) {
            check(&text, printable[i], 1, rows[shift] + i, 1);
            check(&text, printable[i], 0, "", 0);
        }
    }
    EXPECT(RIGHTSHIFT, 1, "");
    EXPECT(LEFTSHIFT, 0, "");
    EXPECT(A, 1, "A");
    EXPECT(TAB, 1, "\033[Z");
    EXPECT(RIGHTSHIFT, 0, "");
    EXPECT(TAB, 1, "\t");
    EXPECT(ENTER, 1, "\n");
    EXPECT(BACKSPACE, 1, "\177");
    EXPECT(ESC, 1, "\033");

    EXPECT(CAPSLOCK, 1, "");
    EXPECT(CAPSLOCK, 2, "");
    EXPECT(CAPSLOCK, 0, "");
    EXPECT(Z, 1, "Z");
    EXPECT(0, 1, "0");
    EXPECT(RIGHTSHIFT, 1, "");
    EXPECT(Z, 1, "z");
    EXPECT(0, 1, ")");
    EXPECT(RIGHTSHIFT, 0, "");
    EXPECT(CAPSLOCK, 1, "");
    EXPECT(CAPSLOCK, 0, "");
    EXPECT(Z, 1, "z");

    EXPECT(LEFTCTRL, 1, "");
    EXPECT(C, 1, "\003");
    EXPECT(SPACE, 1, "\0");
    EXPECT(RIGHTALT, 1, "");
    EXPECT(X, 1, "\033\030");
    EXPECT(RIGHTALT, 0, "");
    EXPECT(LEFTBRACE, 1, "\033");
    EXPECT(BACKSLASH, 1, "\034");
    EXPECT(RIGHTBRACE, 1, "\035");
    EXPECT(6, 1, "\036");
    EXPECT(MINUS, 1, "\037");
    EXPECT(RIGHT, 1, "\033[1;5C");
    EXPECT(LEFTCTRL, 0, "");
    EXPECT(LEFTMETA, 1, "");
    EXPECT(B, 1, "\033b");
    EXPECT(LEFTMETA, 0, "");
    EXPECT(LEFTALT, 1, "");
    EXPECT(Y, 1, "\033y");
    EXPECT(F5, 1, "\033[15;3~");
    EXPECT(LEFTALT, 0, "");

    EXPECT(RIGHTALT, 1, "");
    EXPECT(RIGHTALT, 2, "");
    EXPECT(Y, 1, "\xc2\xa5");
    EXPECT(Y, 2, "\xc2\xa5");
    EXPECT(Y, 0, "");
    EXPECT(E, 1, "\xe2\x82\xac");
    EXPECT(B, 1, "\xc3\xb1");
    EXPECT(C, 1, "\xce\xb2");
    EXPECT(M, 1, "\xc2\xbf");
    EXPECT(N, 1, "\xc3\x91");
    EXPECT(P, 1, "\xc2\xa3");
    EXPECT(V, 1, "\xc2\xa1");
    EXPECT(X, 1, "\xc3\xa7");
    EXPECT(Z, 1, "\xc2\xb5");
    EXPECT(A, 1, "\033a");
    EXPECT(LEFTSHIFT, 1, "");
    EXPECT(Y, 1, "\033Y");
    EXPECT(LEFTSHIFT, 0, "");
    EXPECT(RIGHTALT, 0, "");
    EXPECT(Y, 1, "y");

    EXPECT(UP, 1, "\033[A");
    EXPECT(DOWN, 1, "\033[B");
    EXPECT(RIGHT, 1, "\033[C");
    EXPECT(LEFT, 1, "\033[D");
    EXPECT(HOME, 1, "\033[H");
    EXPECT(END, 1, "\033[F");
    EXPECT(INSERT, 1, "\033[2~");
    EXPECT(DELETE, 1, "\033[3~");
    EXPECT(PAGEUP, 1, "\033[5~");
    EXPECT(PAGEDOWN, 1, "\033[6~");
    EXPECT(F1, 1, "\033OP");
    EXPECT(F2, 1, "\033OQ");
    EXPECT(F3, 1, "\033OR");
    EXPECT(F4, 1, "\033OS");
    EXPECT(F5, 1, "\033[15~");
    EXPECT(F6, 1, "\033[17~");
    EXPECT(F7, 1, "\033[18~");
    EXPECT(F8, 1, "\033[19~");
    EXPECT(F9, 1, "\033[20~");
    EXPECT(F10, 1, "\033[21~");
    EXPECT(F11, 1, "\033[23~");
    EXPECT(F12, 1, "\033[24~");
    EXPECT(RESERVED, 1, "");
    check(&text, 65535, 1, "", 0);
    puts("Palm SSH terminal key encoding tests passed");
    return 0;
}
