#define _POSIX_C_SOURCE 200809L
#include "ir_profile.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void replace_file(const char *path, const uint8_t *bytes, size_t length)
{
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(bytes, 1, length, f) == length);
    assert(fclose(f) == 0);
}

int main(void)
{
    /* Two measured press frames and a measured release from the same A run. */
    struct ir_burst down = {9, {654, 476, 277, 339, 277, 548, 283, 1886, 466}};
    struct ir_burst again = {9, {657, 474, 278, 338, 278, 547, 284, 1882, 493}};
    struct ir_burst up = {9, {654, 477, 278, 340, 129, 694, 284, 1889, 486}};
    struct ir_burst shorter = up;
    shorter.us[4] = 98;
    shorter.us[5] += 31;
    assert(ir_profile_valid(&down) && ir_profile_similar(&down, &again));
    assert(ir_profile_similar(&up, &shorter) && !ir_profile_similar(&down, &shorter));
    struct ir_burst faster = down;
    for (unsigned int i = 0; i < faster.count; ++i)
        faster.us[i] = faster.us[i] * 98 / 100;
    assert(ir_profile_similar(&faster, &down));

    struct ir_profile *p = ir_profile_new(), *loaded = ir_profile_new();
    assert(p && loaded);
    uint8_t hits[256];
    assert(ir_profile_match(p, &down, hits) == 0);
    assert(ir_profile_add(p, 0x1c, &down) == 0);
    assert(ir_profile_add(p, 0x9c, &up) == 0);
    assert(ir_profile_match(p, &again, hits) == 1 && hits[0x1c]);
    assert(ir_profile_match(p, &shorter, hits) == 1 && hits[0x9c]);

    /* A label can have different visible shapes. No tie receives priority. */
    struct ir_burst sparse = {3, {650, 4088, 486}};
    assert(ir_profile_add(p, 0x1c, &sparse) == 0);
    assert(ir_profile_add(p, 0xff, &sparse) == 0);
    assert(ir_profile_match(p, &sparse, hits) == 2 && hits[0x1c] && hits[0xff]);
    while (ir_profile_count(p, 0x1c) < IR_PROFILE_MAX_EXAMPLES)
        assert(ir_profile_add(p, 0x1c, &again) == 0);
    assert(ir_profile_add(p, 0x1c, &again) < 0 && errno == ENOSPC);
    for (unsigned int i = 0; i < 256; ++i) {
        ir_profile_clear(p, (uint8_t)i);
        assert(ir_profile_add(p, (uint8_t)i, &sparse) == 0);
    }
    assert(ir_profile_match(p, &sparse, hits) == 256);
    for (unsigned int i = 0; i < 256; ++i)
        assert(hits[i] == 1);
    assert(ir_profile_add(p, 0xff, &shorter) == 0);

    struct ir_burst bad = down;
    bad.us[0] = 5;
    assert(!ir_profile_valid(&bad) && ir_profile_add(p, 0xff, &bad) < 0 && errno == EINVAL);
    bad = down;
    bad.us[1] = UINT32_MAX;
    assert(!ir_profile_valid(&bad));
    bad.count = IR_MAX_TIMINGS + 1;
    assert(ir_profile_match(p, &bad, hits) == 0 && !hits[0xff]);

    char path[] = "/tmp/palm-ir-profile-test-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && close(fd) == 0);
    assert(ir_profile_save(p, path) == 0 && ir_profile_load(loaded, path) == 0);
    assert(ir_profile_match(loaded, &sparse, hits) == 256);
    assert(ir_profile_match(loaded, &up, hits) == 1 && hits[0xff]);
    assert(ir_profile_count(loaded, 0xff) == 2);

    /* Reject trailing bytes, unknown versions, excessive counts, impossible
     * timings and truncated records. Failed loads preserve the old profile. */
    FILE *f = fopen(path, "ab");
    assert(f && fputc(0, f) == 0 && fclose(f) == 0);
    assert(ir_profile_load(loaded, path) < 0 && errno == EINVAL);
    const uint8_t invalid[][12] = {
        {'P','I','R',2},
        {'P','I','R',1,5},
        {'P','I','R',1,1,128},
        {'P','I','R',1,1,3,1,0,1,0,1,0},
        {'P','I','R',1,1,9},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        replace_file(path, invalid[i], sizeof(invalid[i]));
        assert(ir_profile_load(loaded, path) < 0 && errno == EINVAL);
        assert(ir_profile_match(loaded, &up, hits) == 1 && hits[0xff]);
    }
    ir_profile_clear(p, 0xff);
    assert(ir_profile_save(p, path) == 0 && ir_profile_load(loaded, path) == 0);
    assert(ir_profile_count(loaded, 0xff) == 0);
    assert(ir_profile_match(loaded, &sparse, hits) == 255);
    assert(unlink(path) == 0 && ir_profile_load(loaded, path) < 0 && errno == ENOENT);
    free(p);
    free(loaded);
    puts("Palm learned profile tests passed");
    return 0;
}
