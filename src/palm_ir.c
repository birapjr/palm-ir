#define _POSIX_C_SOURCE 200809L
#include "builtin_input.h"
#include "builtin_unicode.h"
#include "ir_decode.h"
#include "ir_keys.h"
#include "ir_learn.h"
#include "ir_profile.h"
#include "ir_replay.h"
#include "ir_text.h"
#include "ir_tty.h"
#include "lirc_capture.h"
#include "palm_keymap.h"
#include "palm_uinput.h"
#include "screen_terminal.h"
#include "version.h"

#include <errno.h>
#include <getopt.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum operation { MONITOR, SSH_TEXT, BUILTIN, VIRTUAL, TAPS, REPLAY, LEARN, TERMINAL };
enum { RELEASE_TIMEOUT_MS = 2000 };

struct options {
    enum operation op;
    const char *path;
    const char *profile;
    const char *key;
    const char *event_path;
    bool ssh;
    bool verbose;
    bool terminal_symbols;
};

struct output {
    int fd;
    enum operation op;
    bool ssh;
    bool terminal_stdout;
    bool echo_text;
    bool verbose;
    bool terminal_symbols;
    bool symbol_error_reported;
    struct palm_builtin_keys owned;
    struct palm_builtin_keys ssh_owned;
    struct ir_text text;
};

static volatile sig_atomic_t stopped;

static void stop(int sig)
{
    (void)sig;
    stopped = 1;
}

/* Learned timings replace predictions for each trained scan byte. For a
 * partially learned layout, untrained keys still contribute candidates. */
static void identify(const struct ir_burst *burst, const struct ir_profile *profile,
                     uint8_t masks[256], FILE *trace)
{
    ir_candidates(burst, masks);
    if (profile) {
        uint8_t hits[256];
        unsigned int learned = ir_profile_match(profile, burst, hits);
        /* A calibration of just one of the keys sharing a recorded press
         * (e.g. Up and V) still needs the release to distinguish them. */
        bool matched_recorded_press = false;
        if (learned == 1) {
            for (unsigned int raw = 0; raw < 128; ++raw) {
                if (hits[raw] && (masks[raw] & IR_CAPTURE_PAIR)) {
                    matched_recorded_press = true;
                    break;
                }
            }
        }
        for (unsigned int raw = 0; raw < 256; ++raw) {
            if (ir_profile_count(profile, (uint8_t)raw)) {
                /* A single matching calibration can corroborate a recorded
                 * frame. Overlapping calibrations stay ambiguous. */
                uint8_t reference = learned == 1 ? masks[raw] & IR_CAPTURE_PAIR : 0;
                masks[raw] = hits[raw] ? (IR_LEARNED | reference) : 0;
            } else if (learned && !(raw < 128 && matched_recorded_press)) {
                masks[raw] &= (uint8_t)~IR_CAPTURE_PAIR;
            }
        }
    }
    unsigned int count = 0;
    if (trace) {
        fputs("timings (us):", trace);
        for (unsigned int i = 0; i < burst->count; ++i)
            fprintf(trace, " %u", (unsigned)burst->us[i]);
        fputs(" ->", trace);
    }
    for (unsigned int raw = 0; raw < 256; ++raw) {
        const char *name = palm_scan_name((uint8_t)raw);
        if (!name)
            masks[raw] = 0;
        if (!masks[raw])
            continue;
        ++count;
        if (trace && count <= 6)
            fprintf(trace, " %s %s (0x%02x)", name, raw < 128 ? "down" : "up", raw);
    }
    if (trace) {
        if (!count)
            fputs(" unrecognized", trace);
        if (count > 1)
            fprintf(trace, " [ambiguous, %u candidates]", count);
        fputc('\n', trace);
        fflush(trace);
    }
}

static void report(const struct ir_burst *burst, void *profile)
{
    uint8_t masks[256];
    identify(burst, profile, masks, stdout);
}

static int write_text(const struct output *out, unsigned int code,
                      const unsigned char *bytes, size_t size)
{
    if (!size)
        return 0;
    if (out->terminal_stdout && code == KEY_BACKSPACE && size == 1 && bytes[0] == 0x7f) {
        if (fputs("\b \b", stdout) == EOF)
            return -1;
    } else if (fwrite(bytes, 1, size, stdout) != size) {
        return -1;
    }
    return fflush(stdout);
}

static void builtin_symbol(struct output *out, const unsigned char *bytes, size_t size)
{
    const char *route = "Cardputer terminal";
    int rc = palm_terminal_symbol(bytes, size);
    bool no_shell = rc == PALM_TERMINAL_ABSENT;
    if (no_shell && !out->terminal_symbols) {
        route = "APPLaunch";
        rc = palm_builtin_text(bytes, size);
    }

    if (rc == 0) {
        out->symbol_error_reported = false;
        if (out->verbose)
            fprintf(stderr, "%s accepted %.*s\n", route, (int)size, (const char *)bytes);
        return;
    }
    if (out->verbose || !out->symbol_error_reported) {
        fprintf(stderr, "%s did not confirm %.*s: %s.\n",
                route, (int)size, (const char *)bytes, strerror(errno));
        if (no_shell)
            fputs("For terminal input, run ~/palm-ir --terminal at the shell prompt "
                  "on the Cardputer screen. Leave this driver running.\n", stderr);
    }
    out->symbol_error_reported = true;
}

static int emit(void *context, unsigned int code, int value)
{
    struct output *out = context;
    if (out->echo_text || out->op == BUILTIN) {
        unsigned char bytes[IR_TEXT_MAX];
        size_t size = ir_text_key(&out->text, code, value, bytes);
        if (out->echo_text && write_text(out, code, bytes, size) < 0)
            return -1;
        if (out->op == BUILTIN && size && ir_text_altgr_symbol(&out->text, code)) {
            builtin_symbol(out, bytes, size);
            return 0;
        }
    }
    if (out->op == SSH_TEXT)
        return 0;
    /* A skipped optical press (e.g. a physically held key) owns no release. */
    if (out->op == BUILTIN && !value && !out->owned.target[code]) {
        if (out->verbose && code == KEY_RIGHTALT)
            fputs("Palm AltGr released.\n", stderr);
        return 0;
    }
    unsigned int delivered = out->op == BUILTIN && !value ? out->owned.target[code] : code;
    int rc = out->op == BUILTIN ? palm_builtin_key(out->fd, &out->owned, code, value)
                                : palm_uinput_key(out->fd, code, value);
    if (rc < 0 && out->op == BUILTIN && (errno == ENOTSUP || errno == EBUSY)) {
        if (out->verbose && code == KEY_RIGHTALT && errno == ENOTSUP)
            fputs("Palm AltGr held for symbol input.\n", stderr);
        else if (out->verbose)
            fprintf(stderr, "Skipped EV_KEY %u: %s.\n", code,
                    errno == EBUSY ? "already physically held" : "unavailable on built-in keyboard");
        return 0;
    }
    if (rc == 0 && out->verbose) {
        if (out->op == BUILTIN && value)
            delivered = out->owned.target[code];
        fprintf(stderr, "EV_KEY %u %s", delivered, value ? "down" : "up");
        if (delivered != code)
            fprintf(stderr, " (mapped from EV_KEY %u)", code);
        fputc('\n', stderr);
    }
    return rc;
}

static int ssh_tap(void *context, unsigned int code, unsigned int modifiers)
{
    struct output *out = context;
    unsigned int chord[3];
    size_t count = 0;
    if (modifiers & IR_TTY_SHIFT)
        chord[count++] = KEY_LEFTSHIFT;
    if (modifiers & IR_TTY_CTRL)
        chord[count++] = KEY_LEFTCTRL;
    if (modifiers & IR_TTY_ALT)
        chord[count++] = KEY_LEFTALT;

    struct ir_text text = {0};
    unsigned char bytes[IR_TEXT_MAX];
    for (size_t i = 0; i < count; ++i)
        ir_text_key(&text, chord[i], 1, bytes);
    size_t size = ir_text_key(&text, code, 1, bytes);
    if (out->verbose) {
        fprintf(stderr, "SSH input -> %s%s%sEV_KEY %u",
                modifiers & IR_TTY_CTRL ? "Ctrl+" : "",
                modifiers & IR_TTY_ALT ? "Alt+" : "",
                modifiers & IR_TTY_SHIFT ? "Shift+" : "", code);
        if (size == 1 && bytes[0] >= ' ' && bytes[0] <= '~')
            fprintf(stderr, " ('%c')", bytes[0]);
        fputc('\n', stderr);
    }
    if (palm_builtin_chord(out->fd, &out->ssh_owned, code, chord, count) < 0) {
        if (errno != EBUSY && errno != ENOTSUP)
            return -1;
        if (out->verbose)
            fprintf(stderr, "Skipped SSH tap: %s.\n",
                    errno == EBUSY ? "key already held" : "key or modifier unavailable on built-in keyboard");
        return 0;
    }
    return out->echo_text ? write_text(out, code, bytes, size) : 0;
}

/* Compatibility mode for users who want only completed, isolated key taps. */
struct tap {
    int raw;
    uint8_t models;
};

static int feed_tap(struct tap *down, const uint8_t masks[256], struct output *out)
{
    struct tap next = { .raw = -1 };
    for (int raw = 0; raw < 256; ++raw) {
        if (!masks[raw])
            continue;
        if (next.raw >= 0) {
            next.raw = -1;
            break;
        }
        next = (struct tap){raw, masks[raw]};
    }
    if (down->raw >= 0 && next.raw == (down->raw | 0x80) &&
        ir_models_compatible(down->models, next.models)) {
        struct palm_keys keys = {0};
        unsigned int code;
        int value;
        if (palm_translate(&keys, (uint8_t)down->raw, &code, &value) &&
            (emit(out, code, 1) < 0 || emit(out, code, 0) < 0))
            return -1;
    }
    *down = next;
    if (down->raw >= 128)
        down->raw = -1;
    return down->raw >= 0;
}

static int live(int input, struct output *out, const struct ir_profile *profile)
{
    struct ir_capture capture = {0};
    struct ir_keys keys = {0};
    struct tap tap = { .raw = -1 };
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) < 0 || sigaction(SIGTERM, &action, NULL) < 0 ||
        sigaction(SIGHUP, &action, NULL) < 0 || sigaction(SIGPIPE, &action, NULL) < 0) {
        perror("setting up stop signals");
        return EXIT_FAILURE;
    }
    int status = EXIT_SUCCESS;
    struct ir_tty tty = {0};
    if (out->op == BUILTIN && out->ssh && isatty(STDIN_FILENO)) {
        if (ir_tty_open(&tty, STDIN_FILENO) < 0) {
            perror("opening SSH terminal input");
            return EXIT_FAILURE;
        }
        fputs("SSH keyboard ready. Focus a text field on the Cardputer and type here.\n", stderr);
    }
    struct pollfd inputs[] = {
        { .fd = input, .events = POLLIN },
        { .fd = tty.active ? tty.fd : -1, .events = POLLIN },
    };
    FILE *trace = NULL;
    if (out->op == MONITOR || out->verbose)
        trace = out->ssh ? stderr : stdout;
    int64_t deadline = 0;
    while (!stopped) {
        struct ir_burst burst;
        bool active = ir_keys_active(&keys) || tap.raw >= 0;
        int64_t now = ir_now_ms();
        if (now < 0) {
            perror("reading key timeout clock");
            status = EXIT_FAILURE;
            break;
        }
        if (active && now >= deadline) {
            tap.raw = -1;
            if (ir_keys_reset(&keys, emit, out) < 0) {
                perror("releasing idle keys");
                status = EXIT_FAILURE;
                break;
            }
            active = false;
        }
        int64_t wake = active ? deadline : now + 500;
        if (tty.keys.state && tty.deadline < wake)
            wake = tty.deadline;
        if (poll(inputs, 2, wake > now ? (int)(wake - now) : 0) < 0) {
            if (errno == EINTR)
                continue;
            perror("waiting for keyboard input");
            status = EXIT_FAILURE;
            break;
        }
        if (stopped)
            break;
        if (inputs[1].revents || tty.keys.state) {
            if (ir_tty_read(&tty, ssh_tap, out) < 0 && errno != EINTR) {
                perror("forwarding SSH keyboard input");
                status = EXIT_FAILURE;
                break;
            }
        }
        if (!inputs[0].revents)
            continue;
        int rc = ir_next(input, &capture, &burst, 0);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            perror("reading infrared receiver");
            status = EXIT_FAILURE;
            break;
        }
        if (!rc || stopped)
            continue;
        uint8_t masks[256];
        identify(&burst, profile, masks, trace);
        if (out->op == MONITOR)
            continue;
        rc = out->op == TAPS ? feed_tap(&tap, masks, out)
                             : ir_keys_feed(&keys, masks, emit, out);
        if (rc < 0) {
            perror("delivering infrared key");
            status = EXIT_FAILURE;
            break;
        }
        if (rc > 0) {
            int64_t now = ir_now_ms();
            if (now < 0) {
                perror("reading key timeout clock");
                status = EXIT_FAILURE;
                break;
            }
            deadline = now + RELEASE_TIMEOUT_MS;
        }
    }
    if (ir_tty_close(&tty) < 0) {
        perror("restoring SSH terminal");
        status = EXIT_FAILURE;
    }
    if (ir_keys_reset(&keys, emit, out) < 0) {
        perror("releasing infrared keys");
        status = EXIT_FAILURE;
    }
    if (out->op == BUILTIN && palm_builtin_release_all(out->fd, &out->owned) < 0) {
        perror("releasing built-in keys");
        status = EXIT_FAILURE;
    }
    if (out->op == BUILTIN && palm_builtin_release_all(out->fd, &out->ssh_owned) < 0) {
        perror("releasing SSH keyboard keys");
        status = EXIT_FAILURE;
    }
    return status;
}

static void usage(FILE *out)
{
    fputs("Usage: palm-ir [OPTIONS] /dev/lirc1\n"
          "       palm-ir [--profile FILE] --read CAPTURE\n"
          "       palm-ir --learn FILE [--key NAME] /dev/lirc1\n"
          "       palm-ir --terminal\n"
          "       palm-ir --list-keys\n"
          "Default: print the scan codes seen by the built-in IR receiver.\n"
          "  --ssh               Write Palm keystrokes to standard output as you type\n"
          "                      With --builtin, also forward interactive SSH input\n"
          "                      and Palm keypresses to the Cardputer screen\n"
          "  --builtin[=EVENT]   Use the Cardputer keyboard, including held modifiers\n"
          "  --terminal          Open a shell on the Cardputer that accepts Palm symbols\n"
          "  --terminal-symbols  With --builtin, send AltGr symbols only to that shell\n"
          "  --virtual           Create a full Linux keyboard with uinput\n"
          "  --tap               Emit only confirmed, isolated taps via uinput\n"
          "  --profile FILE      Use learned press and release timings\n"
          "  --verbose           Show decoded frames while typing (stderr with --ssh)\n", out);
}

/* Return 1 when ready to run, 0 after help/list, -1 for invalid arguments. */
static int parse(int argc, char **argv, struct options *opt)
{
    static const struct option flags[] = {
        { "ssh", no_argument, NULL, 's' },
        { "terminal", no_argument, NULL, 'T' }, { "terminal-symbols", no_argument, NULL, 'S' },
        { "tap", no_argument, NULL, 't' }, { "virtual", no_argument, NULL, 'u' },
        { "builtin", optional_argument, NULL, 'b' }, { "verbose", no_argument, NULL, 'v' },
        { "learn", required_argument, NULL, 'l' }, { "key", required_argument, NULL, 'k' },
        { "profile", required_argument, NULL, 'p' }, { "read", required_argument, NULL, 'r' },
        { "list-keys", no_argument, NULL, 'K' }, { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    int c;
    while ((c = getopt_long(argc, argv, "vh", flags, NULL)) != -1) {
        switch (c) {
        case 'h': usage(stdout); return 0;
        case 'K':
            for (int i = 0; i < 128; ++i)
                if (palm_scan_name((uint8_t)i))
                    printf("0x%02x %s\n", i, palm_scan_name((uint8_t)i));
            return 0;
        case 'v': opt->verbose = true; continue;
        case 's': opt->ssh = true; continue;
        case 'S': opt->terminal_symbols = true; continue;
        case 'p':
            if (opt->profile)
                return -1;
            opt->profile = optarg;
            continue;
        case 'k': opt->key = optarg; continue;
        }
        if (opt->op != MONITOR)
            return -1;
        switch (c) {
        case 'T': opt->op = TERMINAL; break;
        case 't': opt->op = TAPS; break;
        case 'u': opt->op = VIRTUAL; break;
        case 'b': opt->op = BUILTIN; opt->event_path = optarg; break;
        case 'r': opt->op = REPLAY; opt->path = optarg; break;
        case 'l':
            if (opt->profile)
                return -1;
            opt->op = LEARN;
            opt->profile = optarg;
            break;
        default: return -1;
        }
    }
    if ((opt->key && opt->op != LEARN) || (opt->terminal_symbols && opt->op != BUILTIN))
        return -1;
    if (opt->ssh) {
        if (opt->op == MONITOR)
            opt->op = SSH_TEXT;
        else if (opt->op != BUILTIN && opt->op != VIRTUAL)
            return -1;
    }
    if (opt->op == REPLAY)
        return optind == argc ? 1 : -1;
    if (opt->op == TERMINAL)
        return optind == argc && !opt->profile && !opt->verbose ? 1 : -1;
    if (optind + 1 != argc)
        return -1;
    opt->path = argv[optind];
    return 1;
}

static bool same_output_terminal(void)
{
    struct stat dest, log;
    return isatty(STDOUT_FILENO) && isatty(STDERR_FILENO) &&
           fstat(STDOUT_FILENO, &dest) == 0 && fstat(STDERR_FILENO, &log) == 0 &&
           dest.st_rdev == log.st_rdev;
}

static int run(const struct options *opt, struct ir_profile *profile)
{
    if (opt->op == TERMINAL)
        return palm_terminal_run();
    if (opt->op == REPLAY) {
        FILE *input = fopen(opt->path, "r");
        if (!input) {
            perror(opt->path);
            return EXIT_FAILURE;
        }
        int rc = ir_replay(input, report, profile);
        if (rc < 0)
            perror(opt->path);
        fclose(input);
        return rc < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
    }
    int input = ir_open(opt->path);
    if (input < 0) {
        perror(opt->path);
        return EXIT_FAILURE;
    }
    if (opt->op == LEARN) {
        int status = ir_learn(input, opt->profile, opt->key);
        close(input);
        return status;
    }
    struct output out = { .fd = -1, .op = opt->op, .ssh = opt->ssh,
                          .terminal_stdout = opt->ssh && isatty(STDOUT_FILENO),
                          .echo_text = opt->ssh && !(opt->verbose && same_output_terminal()),
                          .verbose = opt->verbose, .terminal_symbols = opt->terminal_symbols };
    const char *description = "Monitoring Palm timings";
    if (opt->op == BUILTIN) {
        out.fd = palm_builtin_open(opt->event_path);
        if (out.fd < 0) {
            perror("opening built-in TCA8418 event device");
            fputs("List input device names with: grep -H . /sys/class/input/event*/device/name\n", stderr);
            close(input);
            return EXIT_FAILURE;
        }
        description = "Typing through the built-in TCA8418 keyboard";
    } else if (opt->op == VIRTUAL || opt->op == TAPS) {
        out.fd = palm_uinput_open();
        if (out.fd < 0) {
            perror("creating keyboard via /dev/uinput");
            close(input);
            return EXIT_FAILURE;
        }
        description = opt->op == VIRTUAL ? "Typing through the virtual Palm keyboard"
                                         : "Experimental single-key tap input";
    }
    if (opt->op == SSH_TEXT)
        description = "Typing to standard output";
    fprintf(stderr, "%s%s on %s. Press Ctrl-C to stop.\n", description,
            opt->ssh && opt->op != SSH_TEXT ? " and standard output" : "", opt->path);
    int status = live(input, &out, profile);
    if (opt->op == BUILTIN)
        close(out.fd);
    else if (opt->op == VIRTUAL || opt->op == TAPS)
        palm_uinput_close(out.fd);
    close(input);
    return status;
}

int main(int argc, char **argv)
{
    struct options opt = {0};
    int args = parse(argc, argv, &opt);
    if (args < 0)
        usage(stderr);
    if (args <= 0)
        return args < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
    if (opt.op != REPLAY)
        fputs("palm-ir " PALM_IR_VERSION "\n", stderr);
    struct ir_profile *profile = NULL;
    if (opt.profile && opt.op != LEARN) {
        profile = ir_profile_new();
        if (!profile || ir_profile_load(profile, opt.profile) < 0) {
            perror(opt.profile);
            free(profile);
            return EXIT_FAILURE;
        }
    }
    int status = run(&opt, profile);
    free(profile);
    return status;
}
