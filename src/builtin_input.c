#define _POSIX_C_SOURCE 200809L
#include "builtin_input.h"

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define WORD_BITS (sizeof(unsigned long) * CHAR_BIT)
#define BITMAP_WORDS(max_bit) ((max_bit) / WORD_BITS + 1)

static bool has_bit(const unsigned long *map, unsigned int bit)
{
    return (map[bit / WORD_BITS] & (1UL << (bit % WORD_BITS))) != 0;
}

static int require_key(int fd, unsigned int code)
{
    unsigned long keys[BITMAP_WORDS(KEY_MAX)] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0)
        return -1;
    if (code == KEY_RESERVED || code > KEY_MAX || !has_bit(keys, code)) {
        errno = ENOTSUP;
        return -1;
    }
    return 0;
}

static int open_verified(const char *path)
{
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    if (fd < 0)
        return -1;
    char name[128] = {0};
    struct input_id id;
    unsigned long types[BITMAP_WORDS(EV_MAX)] = {0};
    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 &&
        ioctl(fd, EVIOCGID, &id) >= 0 &&
        ioctl(fd, EVIOCGBIT(0, sizeof(types)), types) >= 0) {
        /* Stock Cardputer images use tca8418c, mainline uses tca8418. */
        if ((strcasecmp(name, "tca8418c") && strcasecmp(name, "tca8418") &&
             strcasecmp(name, "tca8418-keypad") && strcasecmp(name, "tca8418_keypad")) ||
            id.bustype != BUS_I2C || !has_bit(types, EV_KEY))
            errno = ENODEV;
        else if (require_key(fd, KEY_A) == 0)
            return fd;
    }
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

int palm_builtin_open(const char *explicit_path)
{
    if (explicit_path)
        return open_verified(explicit_path);

    glob_t nodes = {0};
    int match = glob("/dev/input/event[0-9]*", 0, NULL, &nodes);
    int fd = -1;
    int error = match == GLOB_NOSPACE ? ENOMEM : ENODEV;
    for (size_t i = 0; match == 0 && i < nodes.gl_pathc; ++i) {
        fd = open_verified(nodes.gl_pathv[i]);
        if (fd >= 0)
            break;
        if (errno != ENODEV && errno != ENOENT)
            error = errno;
    }
    globfree(&nodes);
    if (fd < 0)
        errno = error;
    return fd;
}

static int write_events(int fd, const struct input_event *events, size_t count)
{
    while (count != 0) {
        ssize_t bytes = write(fd, events, count * sizeof(*events));
        if (bytes < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (!bytes || (size_t)bytes % sizeof(*events)) {
            errno = EIO;
            return -1;
        }
        size_t sent = (size_t)bytes / sizeof(*events);
        events += sent;
        count -= sent;
    }
    return 0;
}

/* Each symbol has its own event code on the Cardputer Sym layer. The last
 * two columns cover the two published legacy M5Stack device trees. */
struct symbol {
    const char *name;
    uint16_t stock, legacy, earliest;
};

static const struct symbol symbols[][2] = {
    [KEY_GRAVE] = {{"grave", 69, 194, 194}, {"asciitilde", 55, 193, 193}},
    [KEY_MINUS] = {{"minus", 71, 196, 196}, {"underscore", 70, 212, 207}},
    [KEY_EQUAL] = {{"equal", 73, 209, 204}, {"plus", 72, 195, 195}},
    [KEY_LEFTBRACE]  = {{"bracketleft",  74, 201, 201}, {"braceleft",  76, 199, 199}},
    [KEY_RIGHTBRACE] = {{"bracketright", 75, 202, 202}, {"braceright", 77, 200, 200}},
    [KEY_BACKSLASH]  = {{"backslash",    86, 198, 198}, {"bar",        89, 233, 203}},
    [KEY_SEMICOLON]  = {{"semicolon",    79, 211, 206}, {"colon",      80, 210, 205}},
    [KEY_APOSTROPHE] = {{"apostrophe",   81, 216, 211}, {"quotedbl",   82, 217, 212}},
    /* The earliest map uses native KEY_COMMA and has no separate comma code. */
    [KEY_COMMA]      = {{"comma", 90, 231, KEY_RESERVED}, {"less",     83, 214, 209}},
    [KEY_DOT]        = {{"period",       91, 232, 213}, {"greater",    85, 215, 210}},
    [KEY_SLASH]      = {{"slash",        92, 197, 197}, {"question",   93, 213, 208}},
};

/* APPLaunch reads the first symbol on each keycode line. An advertised
 * native code is usable only if the installed map hasn't repurposed it. */
static int mapped_symbol(FILE *keymap, const struct symbol *wanted, unsigned int source,
                         const unsigned long *supported)
{
    char line[256];
    int target = KEY_RESERVED;
    bool native = has_bit(supported, source);
    while (fgets(line, sizeof(line), keymap)) {
        unsigned int code;
        char symbol[64];
        if (sscanf(line, " keycode %u = %63[^# \t\r\n]", &code, symbol) != 2 ||
            code == KEY_RESERVED || code > KEY_MAX)
            continue;
        if (code == source)
            native = false;
        if (target == KEY_RESERVED && strcmp(symbol, wanted->name) == 0 &&
            has_bit(supported, code))
            target = (int)code;
    }
    if (ferror(keymap))
        return -1;
    return native ? (int)source : target;
}

static int factory_symbol(const struct symbol *wanted, unsigned int source,
                          const unsigned long *supported, bool vendor)
{
    /* Of the source codes in symbols[], only minus and equal are free on
     * the modern layout. For example, native comma and dot mean '&' and '*'. */
    bool modern = vendor && has_bit(supported, KEY_KP7);
    if (has_bit(supported, source) && (!modern || source == KEY_MINUS || source == KEY_EQUAL))
        return (int)source;
    if (modern)
        return wanted->stock;
    if (!vendor || !has_bit(supported, 196))
        return KEY_RESERVED;
    if (wanted->legacy == wanted->earliest)
        return wanted->legacy;

    /* The two legacy layouts assign different symbols to 210, 211 and 212.
     * Identify the layout using codes exclusive to each published map. */
    bool later_map = has_bit(supported, symbols[KEY_APOSTROPHE][0].legacy);
    bool earlier_map = has_bit(supported, symbols[KEY_SEMICOLON][0].earliest);
    if (later_map != earlier_map)
        return later_map ? wanted->legacy : wanted->earliest;

    /* Some devices advertise only a subset of the symbol codes. */
    bool legacy = has_bit(supported, wanted->legacy);
    bool earliest = has_bit(supported, wanted->earliest);
    if (legacy == earliest)
        return KEY_RESERVED;
    return legacy ? wanted->legacy : wanted->earliest;
}

static int symbol_target(int fd, unsigned int source)
{
    unsigned long supported[BITMAP_WORDS(KEY_MAX)] = {0};
    unsigned long down[BITMAP_WORDS(KEY_MAX)] = {0};
    char name[128] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(supported)), supported) < 0 ||
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0)
        return -1;
    bool vendor = strcasecmp(name, "tca8418c") == 0;
    if (!vendor && has_bit(supported, source))
        return (int)source;
    if (ioctl(fd, EVIOCGKEY(sizeof(down)), down) < 0)
        return -1;
    bool shifted = has_bit(down, KEY_LEFTSHIFT) || has_bit(down, KEY_RIGHTSHIFT);
    const struct symbol *wanted = &symbols[source][shifted];
    FILE *keymap = fopen("/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map", "r");
    int target;
    if (keymap) {
        target = mapped_symbol(keymap, wanted, source, supported);
        int error = errno;
        fclose(keymap);
        if (target < 0) {
            errno = error;
            return -1;
        }
    } else {
        if (errno != ENOENT && errno != EACCES)
            return -1;
        target = factory_symbol(wanted, source, supported, vendor);
    }
    if (target == KEY_RESERVED || !has_bit(supported, (unsigned int)target)) {
        errno = ENOTSUP;
        return -1;
    }
    return target;
}

static int target_for(int fd, unsigned int code)
{
    if (code < sizeof(symbols) / sizeof(symbols[0]) && symbols[code][0].name)
        return symbol_target(fd, code);
    if (require_key(fd, code) == 0)
        return (int)code;
    if (errno != ENOTSUP)
        return -1;
    if (code == KEY_RIGHTSHIFT && require_key(fd, KEY_LEFTSHIFT) == 0)
        return KEY_LEFTSHIFT;
    return -1;
}

static int is_down(int fd, unsigned int code)
{
    unsigned long down[BITMAP_WORDS(KEY_MAX)] = {0};
    if (ioctl(fd, EVIOCGKEY(sizeof(down)), down) < 0)
        return -1;
    return has_bit(down, code);
}

int palm_builtin_tap(int fd, unsigned int code)
{
    int target = target_for(fd, code);
    if (target < 0)
        return -1;
    int down = is_down(fd, target);
    if (down < 0)
        return -1;
    if (down) {
        errno = EBUSY;
        return -1;
    }

    const struct input_event tap[] = {
        { .type = EV_KEY, .code = (__u16)target, .value = 1 },
        { .type = EV_SYN, .code = SYN_REPORT },
        { .type = EV_KEY, .code = (__u16)target, .value = 0 },
        { .type = EV_SYN, .code = SYN_REPORT },
    };
    if (write_events(fd, tap, 4) == 0)
        return 0;

    /* A short write may have delivered the press before the device failed. */
    int error = errno;
    (void)write_events(fd, tap + 2, 2);
    errno = error;
    return -1;
}

int palm_builtin_key(int fd, struct palm_builtin_keys *owned, unsigned int code, int value)
{
    if (code == KEY_RESERVED || code >= KEY_CNT || (value != 0 && value != 1)) {
        errno = EINVAL;
        return -1;
    }
    int target = owned->target[code];
    if ((target != 0) == (value != 0))
        return 0;
    if (value) {
        target = target_for(fd, code);
        if (target < 0)
            return -1;
    }
    /* Two Palm Shifts can share one physical Shift. */
    for (unsigned int i = 0; i < KEY_CNT; ++i) {
        if (i != code && owned->target[i] == target) {
            owned->target[code] = value ? (uint16_t)target : 0;
            return 0;
        }
    }

    if (value) {
        int down = is_down(fd, target);
        if (down < 0)
            return -1;
        if (down) {
            errno = EBUSY;
            return -1;
        }
    }
    const struct input_event events[] = {
        { .type = EV_KEY, .code = (__u16)target, .value = value },
        { .type = EV_SYN, .code = SYN_REPORT },
    };
    /* If only EV_KEY reaches the kernel, cleanup must still attempt key-up. */
    owned->target[code] = (uint16_t)target;
    if (write_events(fd, events, 2) < 0)
        return -1;
    if (!value)
        owned->target[code] = 0;
    return 0;
}

int palm_builtin_chord(int fd, struct palm_builtin_keys *owned, unsigned int code,
                       const unsigned int *modifiers, size_t count)
{
    int error = 0;
    for (size_t i = 0; i < count; ++i) {
        if (palm_builtin_key(fd, owned, modifiers[i], 1) < 0 && errno != EBUSY) {
            error = errno;
            break;
        }
    }
    if (!error && palm_builtin_key(fd, owned, code, 1) < 0)
        error = errno;
    if (palm_builtin_key(fd, owned, code, 0) < 0)
        error = errno;
    while (count) {
        if (palm_builtin_key(fd, owned, modifiers[--count], 0) < 0)
            error = errno;
    }
    if (error)
        errno = error;
    return error ? -1 : 0;
}

int palm_builtin_release_all(int fd, struct palm_builtin_keys *owned)
{
    int error = 0;
    for (unsigned int code = 1; code < KEY_CNT; ++code)
        if (owned->target[code] && palm_builtin_key(fd, owned, code, 0) < 0 && !error)
            error = errno;
    if (error) {
        errno = error;
        return -1;
    }
    return 0;
}
