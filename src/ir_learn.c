#define _POSIX_C_SOURCE 200809L
#include "ir_learn.h"
#include "ir_profile.h"
#include "palm_keymap.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <unistd.h>

/* Physical order on the US keyboard. For unlabeled entries use the keymap's
 * canonical name. The second column gives the keycap legend where useful. */
static const struct {
    uint8_t scan;
    const char *legend;
} layout[] = {
    {0x0e, "`"}, {0x16, NULL}, {0x1e, NULL}, {0x26, NULL}, {0x25, NULL},
    {0x2e, NULL}, {0x36, NULL}, {0x3d, NULL}, {0x3e, NULL}, {0x46, NULL},
    {0x45, NULL}, {0x4e, "-"}, {0x55, "="}, {0x66, "Backspace"},
    {0x0d, "Tab"}, {0x15, NULL}, {0x1d, NULL}, {0x24, NULL}, {0x2d, NULL},
    {0x2c, NULL}, {0x35, NULL}, {0x3c, NULL}, {0x43, NULL}, {0x44, NULL},
    {0x4d, NULL}, {0x54, "["}, {0x5b, "]"}, {0x5d, "\\"},
    {0x58, "Caps Lock"}, {0x1c, NULL}, {0x1b, NULL}, {0x23, NULL}, {0x2b, NULL},
    {0x34, NULL}, {0x33, NULL}, {0x3b, NULL}, {0x42, NULL}, {0x4b, NULL},
    {0x4c, ";"}, {0x52, "'"}, {0x5a, "Enter"},
    {0x12, "Left Shift"}, {0x1a, NULL}, {0x22, NULL}, {0x21, NULL}, {0x2a, NULL},
    {0x32, NULL}, {0x31, NULL}, {0x3a, NULL}, {0x48, ","}, {0x49, "."},
    {0x4a, "/"}, {0x28, "Up"}, {0x59, "Right Shift"},
    {0x14, "Ctrl"}, {0x02, "Fn"}, {0x03, "Cmd/Win"}, {0x11, "Alt/Home"},
    {0x29, "Space"}, {0x30, "AltGr"}, {0x5e, "Left"}, {0x60, "Down"},
    {0x2f, "Right"}, {0x1f, "Delete"},
};

struct sample_pair {
    struct ir_burst down, up;
};

/* Ignore unrelated bursts without extending the phase deadline. */
static int next_valid(int fd, struct ir_capture *capture, struct ir_burst *burst,
                      int64_t deadline)
{
    for (;;) {
        int64_t now = ir_now_ms();
        if (now < 0)
            return -1;
        if (now >= deadline)
            return 0;
        int rc = ir_next(fd, capture, burst, (int)(deadline - now));
        if (rc <= 0 || ir_profile_valid(burst))
            return rc;
    }
}

static int record_pair(int fd, const char *legend, struct sample_pair *pair)
{
    struct ir_capture capture = {0};
    struct ir_burst other;
    /* Finish queued traffic from the previous gesture before asking for a
     * fresh press. A quiet interval exceeds the board's normal RX timeout. */
    int64_t deadline = ir_now_ms() + 1000;
    int rc;
    while ((rc = ir_next(fd, &capture, &other, 80)) > 0) {
        if (ir_now_ms() >= deadline) {
            fputs("Receiver is busy. Release all Palm keys and try again.\n", stderr);
            return 0;
        }
    }
    if (rc < 0)
        return -1;
    capture = (struct ir_capture){0};
    fprintf(stderr, "Press and HOLD %s until the release prompt.\n", legend);
    rc = next_valid(fd, &capture, &pair->down, ir_now_ms() + 6000);
    if (rc == 0)
        fputs("No Palm-shaped press received. Check the wand alignment.\n", stderr);
    if (rc <= 0)
        return rc;

    /* Listen while the key stays held. A different burst here can be an
     * early release, another key or an unstable optical signal. */
    deadline = ir_now_ms() + 400;
    while ((rc = next_valid(fd, &capture, &other, deadline)) > 0) {
        if (!ir_profile_similar(&pair->down, &other)) {
            fputs("Timings changed during the hold. Release the key and retry.\n", stderr);
            return 0;
        }
    }
    if (rc < 0)
        return -1;
    fprintf(stderr, "Release %s now.\n", legend);
    deadline = ir_now_ms() + 6000;
    while ((rc = next_valid(fd, &capture, &pair->up, deadline)) > 0) {
        if (!ir_profile_similar(&pair->down, &pair->up))
            return 1;
    }
    if (rc == 0)
        fputs("No distinct release received. Retry, or skip if press and release look identical.\n", stderr);
    return rc;
}

enum choice { START, SKIP, QUIT };

static enum choice prompt(const char *legend, unsigned int sample)
{
    for (;;) {
        fprintf(stderr, "\n%s  [%u/2]  Release all Palm keys. Enter to start, s to skip, q to quit.\n",
                legend, sample);
        char line[32];
        if (!fgets(line, sizeof(line), stdin))
            return QUIT;
        if (line[0] == '\n' || line[0] == '\r')
            return START;
        if (line[0] == 's' || line[0] == 'S')
            return SKIP;
        if (line[0] == 'q' || line[0] == 'Q')
            return QUIT;
    }
}

static int write_pair(struct ir_profile *p, const char *path, uint8_t scan,
                     const struct sample_pair pair[2])
{
    ir_profile_clear(p, scan);
    ir_profile_clear(p, scan | 0x80);
    for (unsigned int i = 0; i < 2; ++i) {
        if (ir_profile_add(p, scan, &pair[i].down) < 0 ||
            ir_profile_add(p, scan | 0x80, &pair[i].up) < 0)
            return -1;
    }
    return ir_profile_save(p, path);
}

static int open_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash)
        return open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (slash == path)
        return open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    char *dir = strndup(path, (size_t)(slash - path));
    if (!dir)
        return -1;
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int error = errno;
    free(dir);
    errno = error;
    return fd;
}

/* Saving uses rename, so locking the profile inode would lose the lock at
 * the next replacement. The parent directory stays stable. Hold its lock
 * only while merging this key with the latest complete file. */
static int save_pair(struct ir_profile **current, const char *path, uint8_t scan,
                     const struct sample_pair pair[2], bool replace)
{
    int dir = open_parent_dir(path);
    if (dir < 0)
        return -1;
    struct ir_profile *latest = NULL;
    int result = -1, error;
    if (flock(dir, LOCK_EX) < 0)
        goto done;
    latest = ir_profile_new();
    if (!latest || (ir_profile_load(latest, path) < 0 && errno != ENOENT))
        goto done;
    if (!replace && ir_profile_count(latest, scan) >= 2 &&
        ir_profile_count(latest, scan | 0x80) >= 2)
        result = 0;
    else if (write_pair(latest, path, scan, pair) == 0)
        result = 1;
    if (result >= 0) {
        free(*current);
        *current = latest;
        latest = NULL;
    }
done:
    error = errno;
    free(latest);
    close(dir);
    errno = error;
    return result;
}

static void report_aliases(const struct ir_profile *p, uint8_t scan,
                           const struct sample_pair pair[2])
{
    uint8_t down[2][256], up[2][256];
    for (unsigned int i = 0; i < 2; ++i) {
        ir_profile_match(p, &pair[i].down, down[i]);
        ir_profile_match(p, &pair[i].up, up[i]);
    }
    for (unsigned int k = 0; k < 128; ++k) {
        const char *name = palm_scan_name((uint8_t)k);
        if (k != scan && name && (down[0][k] || down[1][k]) &&
            (up[0][k | 0x80] || up[1][k | 0x80]))
            fprintf(stderr, "%s and %s have overlapping press and release timings. Their taps may be ambiguous.\n",
                    palm_scan_name(scan), name);
    }
}

static bool key_named(const char *request, const char *name, const char *legend)
{
    if (!strcasecmp(request, name) || !strcasecmp(request, legend))
        return true;
    /* Accept either printed name on a dual-purpose Palm/Pocket PC key. */
    const char *slash = strchr(legend, '/');
    if (!slash || slash == legend)
        return false;
    size_t first_len = (size_t)(slash - legend);
    return !strcasecmp(request, slash + 1) ||
           (strlen(request) == first_len && !strncasecmp(request, legend, first_len));
}

int ir_learn(int fd, const char *profile_path, const char *only_key)
{
    /* Earlier versions listed the physical Start key under its old Linux mapping. */
    if (only_key && !strcasecmp(only_key, "LEFTMETA"))
        only_key = "START";
    struct ir_profile *profile = ir_profile_new();
    if (!profile || (ir_profile_load(profile, profile_path) < 0 && errno != ENOENT)) {
        perror(profile_path);
        free(profile);
        return EXIT_FAILURE;
    }
    fputs("Use the Cardputer keyboard or SSH terminal for prompts. Point the Palm wand at the receiver.\n", stderr);
    int status = EXIT_SUCCESS;
    bool found = false;
    for (size_t i = 0; i < sizeof(layout) / sizeof(layout[0]); ++i) {
        uint8_t scan = layout[i].scan;
        const char *name = palm_scan_name(scan);
        const char *legend = layout[i].legend ? layout[i].legend : name;
        if (only_key && !key_named(only_key, name, legend))
            continue;
        found = true;
        if (!only_key && ir_profile_count(profile, scan) >= 2 &&
            ir_profile_count(profile, scan | 0x80) >= 2)
            continue;

        struct sample_pair pair[2];
        unsigned int n = 0;
        while (n < 2) {
            enum choice choice = prompt(legend, n + 1);
            if (choice == QUIT)
                goto done;
            if (choice == SKIP)
                break;
            int rc = record_pair(fd, legend, &pair[n]);
            if (rc < 0) {
                perror("reading infrared receiver");
                status = EXIT_FAILURE;
                goto done;
            }
            if (!rc)
                continue;
            if (n == 1 && (!ir_profile_similar(&pair[0].down, &pair[1].down) ||
                           !ir_profile_similar(&pair[0].up, &pair[1].up) ||
                           ir_profile_similar(&pair[0].down, &pair[1].up) ||
                           ir_profile_similar(&pair[1].down, &pair[0].up))) {
                fputs("The two gestures differed or their press and release overlap. Collect both again.\n", stderr);
                n = 0;
                continue;
            }
            ++n;
        }
        if (n == 2) {
            int saved = save_pair(&profile, profile_path, scan, pair, only_key != NULL);
            if (saved < 0) {
                perror(profile_path);
                status = EXIT_FAILURE;
                goto done;
            }
            if (!saved) {
                fprintf(stderr, "%s was already saved by another training session.\n", legend);
                continue;
            }
            fprintf(stderr, "Saved %s (%s) to %s.\n", legend, name, profile_path);
            report_aliases(profile, scan, pair);
        }
    }
    if (only_key && !found) {
        fprintf(stderr, "Unknown Palm key '%s'. Use its US keycap or Linux key name, for example A or LEFTSHIFT.\n", only_key);
        status = EXIT_FAILURE;
    }
done:
    free(profile);
    return status;
}
