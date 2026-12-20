#include "ir_tty_keys.h"

/* These checks must run even when the driver is built with NDEBUG. */
#undef NDEBUG
#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

struct event {
    unsigned int code;
    unsigned int mods;
    unsigned int count;
};

static int record(void *ctx, unsigned int code, unsigned int mods)
{
    struct event *event = ctx;
    event->code = code;
    event->mods = mods;
    ++event->count;
    return 0;
}

static void feed(struct ir_tty_keys *keys, struct event *event, const char *input, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        assert(ir_tty_feed(keys, (unsigned char)input[i], record, event) == 0);
}

static void check(const char *input, size_t size, unsigned int code, unsigned int mods)
{
    struct ir_tty_keys keys = {0};
    struct event event = {0};
    feed(&keys, &event, input, size);
    assert(ir_tty_flush(&keys, record, &event) == 0);
    assert(event.count == (code != KEY_RESERVED));
    assert(event.code == code && event.mods == mods);
}

#define CASE(sequence, code, mods) check(sequence, sizeof(sequence) - 1, KEY_##code, mods)

static int fail(void *ctx, unsigned int code, unsigned int mods)
{
    (void)ctx;
    (void)code;
    (void)mods;
    return -1;
}

int main(void)
{
    CASE("a", A, 0);
    CASE("K", K, IR_TTY_SHIFT);
    CASE("0", 0, 0);
    CASE("!", 1, IR_TTY_SHIFT);
    CASE("\\", BACKSLASH, 0);
    CASE("|", BACKSLASH, IR_TTY_SHIFT);
    CASE(":", SEMICOLON, IR_TTY_SHIFT);
    CASE("\"", APOSTROPHE, IR_TTY_SHIFT);
    CASE("~", GRAVE, IR_TTY_SHIFT);
    CASE(" ", SPACE, 0);
    CASE("\r", ENTER, 0);
    CASE("\n", ENTER, 0);
    CASE("\177", BACKSPACE, 0);
    CASE("\b", BACKSPACE, 0);
    CASE("\t", TAB, 0);
    CASE("\0", SPACE, IR_TTY_CTRL);
    CASE("\023", S, IR_TTY_CTRL);
    CASE("\032", Z, IR_TTY_CTRL);
    CASE("\034", BACKSLASH, IR_TTY_CTRL);
    CASE("\033x", X, IR_TTY_ALT);
    CASE("\033K", K, IR_TTY_ALT | IR_TTY_SHIFT);
    CASE("\033\024", T, IR_TTY_ALT | IR_TTY_CTRL);
    CASE("\033", ESC, 0);
    CASE("\033[A", UP, 0);
    CASE("\033OB", DOWN, 0);
    CASE("\033[1;5C", RIGHT, IR_TTY_CTRL);
    CASE("\033[1;8D", LEFT, IR_TTY_SHIFT | IR_TTY_ALT | IR_TTY_CTRL);
    CASE("\033[Z", TAB, IR_TTY_SHIFT);
    CASE("\033[H", HOME, 0);
    CASE("\033[8~", END, 0);
    CASE("\033[2~", INSERT, 0);
    CASE("\033[3~", DELETE, 0);
    CASE("\033[5~", PAGEUP, 0);
    CASE("\033[6;2~", PAGEDOWN, IR_TTY_SHIFT);
    CASE("\033OP", F1, 0);
    CASE("\033[[E", F5, 0);
    CASE("\033[15;3~", F5, IR_TTY_ALT);
    CASE("\033[24~", F12, 0);
    CASE("\033[24;9~", RESERVED, 0);
    CASE("\033[1;3;2A", RESERVED, 0);
    CASE("\033[?1004h", RESERVED, 0);
    CASE("\033[<0;20;20M", RESERVED, 0);
    CASE("\033[Mabc", RESERVED, 0);
    CASE("\033[200~", RESERVED, 0);
    CASE("\033[999999999999999999999;1~", RESERVED, 0);
    CASE("\033[1;3", RESERVED, 0);
    CASE("\033]10;rgb:ffff/0000/9999\033\\", RESERVED, 0);
    CASE("\xC3\x9B", RESERVED, 0);

    struct ir_tty_keys keys = {0};
    struct event event = {0};
    feed(&keys, &event, "\033", 1);
    assert(event.count == 0 && keys.state != 0);
    feed(&keys, &event, "[1;", 3);
    assert(event.count == 0);
    feed(&keys, &event, "5D", 2);
    assert(keys.state == 0 && event.count == 1 && event.code == KEY_LEFT &&
           event.mods == IR_TTY_CTRL);
    feed(&keys, &event, "\033[?", 3);
    assert(ir_tty_flush(&keys, record, &event) == 0 && event.count == 1);
    feed(&keys, &event, "b", 1);
    assert(event.count == 2 && event.code == KEY_B && event.mods == 0);
    feed(&keys, &event, "\033\033", 2);
    assert(event.count == 3 && event.code == KEY_ESC && keys.state != 0);
    assert(ir_tty_flush(&keys, fail, NULL) == -1 && keys.state == 0);
    assert(ir_tty_feed(&keys, 'x', fail, NULL) == -1);
    puts("Palm SSH input key decoding tests passed");
    return 0;
}
