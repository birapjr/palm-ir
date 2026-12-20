#define _POSIX_C_SOURCE 200809L
#include "ir_profile.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct example {
    struct ir_burst burst;
    double bit_us;
};

struct ir_profile {
    uint8_t counts[256];
    struct example examples[256][IR_PROFILE_MAX_EXAMPLES];
};

struct ir_profile *ir_profile_new(void)
{
    return calloc(1, sizeof(struct ir_profile));
}

unsigned int ir_profile_count(const struct ir_profile *profile, uint8_t raw)
{
    return profile->counts[raw];
}

void ir_profile_clear(struct ir_profile *profile, uint8_t raw)
{
    profile->counts[raw] = 0;
}

static double bit_time(const struct ir_burst *b)
{
    if (!b || b->count < 3 || b->count > IR_MAX_TIMINGS || !(b->count & 1u))
        return 0;
    uint64_t span = 0;
    for (unsigned int i = 0; i < b->count; ++i) {
        if (b->us[i] == 0)
            return 0;
        if (i + 1 < b->count)
            span += b->us[i];
    }
    double t = (double)span / 46.0;
    double header = b->us[0], trailer = b->us[b->count - 1];
    if (t < 98 || t > 108 || header < 5.5 * t || header > 7.5 * t ||
        trailer < 4.0 * t || trailer > 5.5 * t)
        return 0;
    return t;
}

bool ir_profile_valid(const struct ir_burst *burst)
{
    return bit_time(burst) != 0;
}

static bool near(double a, double b, double tolerance)
{
    return a >= b - tolerance && a <= b + tolerance;
}

static bool same_marks(const struct ir_burst *a, double ta, const struct ir_burst *b, double tb)
{
    if (a->count != b->count)
        return false;
    /* Delimiters establish the bit clock. Compare only the interior marks,
     * using their absolute leading edges so a shorter preceding pulse and a
     * correspondingly longer space do not count as two independent errors. */
    unsigned int sa = 0, sb = 0;
    for (unsigned int i = 2; i + 1 < a->count; i += 2) {
        sa += a->us[i - 2] + a->us[i - 1];
        sb += b->us[i - 2] + b->us[i - 1];
        if (!near(sa / ta, sb / tb, 0.45) ||
            !near(a->us[i] / ta, b->us[i] / tb, 0.50))
            return false;
    }
    return true;
}

bool ir_profile_similar(const struct ir_burst *a, const struct ir_burst *b)
{
    double ta = bit_time(a), tb = bit_time(b);
    return ta != 0 && tb != 0 && same_marks(a, ta, b, tb);
}

int ir_profile_add(struct ir_profile *p, uint8_t raw, const struct ir_burst *b)
{
    double t = bit_time(b);
    if (t == 0) {
        errno = EINVAL;
        return -1;
    }
    if (p->counts[raw] == IR_PROFILE_MAX_EXAMPLES) {
        errno = ENOSPC;
        return -1;
    }
    struct example *example = &p->examples[raw][p->counts[raw]++];
    example->burst.count = b->count;
    memcpy(example->burst.us, b->us, b->count * sizeof(b->us[0]));
    example->bit_us = t;
    return 0;
}

unsigned int ir_profile_match(const struct ir_profile *p, const struct ir_burst *b,
                              uint8_t hits[256])
{
    memset(hits, 0, 256);
    double t = bit_time(b);
    if (t == 0)
        return 0;
    unsigned int found = 0;
    for (unsigned int raw = 0; raw < 256; ++raw) {
        for (unsigned int i = 0; i < p->counts[raw]; ++i) {
            const struct example *e = &p->examples[raw][i];
            if (same_marks(b, t, &e->burst, e->bit_us)) {
                hits[raw] = 1;
                ++found;
                break;
            }
        }
    }
    return found;
}

/* Versioned binary format: magic, 256 groups in raw-code order. Each group
 * has a one-byte example count. Each example has a one-byte timing count and
 * that many unsigned 16-bit little-endian durations in microseconds. */
static const uint8_t magic[] = {'P', 'I', 'R', 1};

static int write_profile(FILE *f, const struct ir_profile *p)
{
    if (fwrite(magic, 1, sizeof(magic), f) != sizeof(magic))
        return -1;
    for (unsigned int raw = 0; raw < 256; ++raw) {
        if (fputc(p->counts[raw], f) == EOF)
            return -1;
        for (unsigned int i = 0; i < p->counts[raw]; ++i) {
            const struct ir_burst *b = &p->examples[raw][i].burst;
            if (fputc((int)b->count, f) == EOF)
                return -1;
            for (unsigned int j = 0; j < b->count; ++j) {
                uint32_t us = b->us[j];
                if (fputc((int)(us & 255), f) == EOF || fputc((int)(us >> 8), f) == EOF)
                    return -1;
            }
        }
    }
    return 0;
}

int ir_profile_save(const struct ir_profile *p, const char *path)
{
    static const char suffix[] = ".tmp.XXXXXX";
    size_t len = strlen(path);
    if (len > SIZE_MAX - sizeof(suffix)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    char *tmp = malloc(len + sizeof(suffix));
    if (!tmp)
        return -1;
    memcpy(tmp, path, len);
    memcpy(tmp + len, suffix, sizeof(suffix));
    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return -1;
    }
    int error = 0;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        error = errno;
        close(fd);
    } else {
        if (write_profile(f, p) < 0 || fflush(f) == EOF || fsync(fd) < 0)
            error = errno;
        if (fclose(f) == EOF && !error)
            error = errno;
    }
    if (!error && rename(tmp, path) < 0)
        error = errno;
    if (error)
        unlink(tmp);
    free(tmp);
    if (error)
        errno = error;
    return error ? -1 : 0;
}

static int read_profile(FILE *f, struct ir_profile *p)
{
    uint8_t header[sizeof(magic)];
    if (fread(header, 1, sizeof(header), f) != sizeof(header) ||
        memcmp(header, magic, sizeof(magic)))
        return -1;
    for (unsigned int raw = 0; raw < 256; ++raw) {
        int n = fgetc(f);
        if (n == EOF || n > IR_PROFILE_MAX_EXAMPLES)
            return -1;
        for (int i = 0; i < n; ++i) {
            int count = fgetc(f);
            if (count < 3 || count > IR_MAX_TIMINGS || !(count & 1))
                return -1;
            struct ir_burst b = {.count = (unsigned int)count};
            for (int j = 0; j < count; ++j) {
                int lo = fgetc(f), hi = fgetc(f);
                if (lo == EOF || hi == EOF)
                    return -1;
                b.us[j] = (uint32_t)(lo + 256 * hi);
            }
            if (ir_profile_add(p, (uint8_t)raw, &b) < 0)
                return -1;
        }
    }
    return fgetc(f) == EOF && !ferror(f) ? 0 : -1;
}

int ir_profile_load(struct ir_profile *p, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct ir_profile *next = ir_profile_new();
    int error = next ? 0 : ENOMEM;
    if (next && read_profile(f, next) < 0)
        error = ferror(f) ? EIO : EINVAL;
    if (fclose(f) == EOF && !error)
        error = errno;
    if (!error)
        *p = *next;
    free(next);
    if (error)
        errno = error;
    return error ? -1 : 0;
}
