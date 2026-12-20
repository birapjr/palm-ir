#include "ir_decode.h"

#include <stdbool.h>
#include <string.h>

struct mark {
    double start;
    double width;
};

static bool near(double value, double expected, double tolerance)
{
    return value >= expected - tolerance && value <= expected + tolerance;
}

/* Leading edges and pulse widths in bit slots, measured from labelled taps.
 * A matching frame contributes a candidate. Only a matching press/release
 * pair gets priority over keys with the same predicted pulse geometry. */
struct captured_frame {
    uint8_t raw;
    unsigned int count;
    double interior_tolerance[4]; /* One width tolerance per interior mark, in order. */
    struct mark marks[6];
};

/* R, Right and Y releases overlap. The preceding press identifies the key. */
#define R_RIGHT_Y_RELEASE(raw) \
    {raw, 4, {0.18, 0.18}, {{0, 6.37}, {22, 8.49}, {33, 6.67}, {46, 4.71}}}

/* V and Up can both have a long press mark at slot 11 followed by a short
 * mark at slot 38 (88-97 us). Their measured releases separate the keys. */
#define V_UP_PRESS(raw) \
    {raw, 4, {0.12, 0.12}, {{0, 6.38}, {11, 8.66}, {38, 0.94}, {46, 4.82}}}

static const struct captured_frame captured_frames[] = {
    /* Enter presses had either an 88 us or a 132 us mark at slot 40.
     * The wider form also fits Caps Lock. Confirm both with Enter's release. */
    {0x5a, 5, {0.18, 0.18, 0.18}, {{0, 6.36}, {11, 3.25}, {26, 3.48}, {40, 0.85}, {46, 4.76}}},
    {0x5a, 5, {0.12, 0.12, 0.12}, {{0, 6.36}, {11, 3.24}, {26, 3.48}, {40, 1.28}, {46, 4.75}}},
    /* Enter presses without the slot-40 pulse. Either interior pulse can
     * be shorter: 84 us at slot 11 or 123 us at slot 26. */
    {0x5a, 4, {0.12, 0.12}, {{0, 6.36}, {11, 3.22}, {26, 3.56}, {46, 4.70}}},
    {0x5a, 4, {0.12, 0.12}, {{0, 6.36}, {11, 0.82}, {26, 3.56}, {46, 4.70}}},
    {0x5a, 4, {0.12, 0.12}, {{0, 6.36}, {11, 3.22}, {26, 1.19}, {46, 4.70}}},
    /* On release the slot-26 mark ranged from 469 to 497 us. One release
     * had an 87 us mark at slot 11 instead of the usual 330 us. */
    {0xda, 4, {0.18, 0.20}, {{0, 6.36}, {11, 3.20}, {26, 4.72}, {46, 4.45}}},
    {0xda, 4, {0.12, 0.12}, {{0, 6.36}, {11, 0.84}, {26, 4.82}, {46, 4.74}}},
    /* Q up also fits unassigned 0x97 in the mixed-gap model. The observed
     * release can finish Q immediately when its press is already held. */
    {0x95, 5, {0.18, 0.18, 0.18}, {{0, 6.35}, {17, 1.51}, {22, 3.23}, {33, 4.71}, {46, 4.71}}},
    /* P: the receiver joins some one-slot gaps while leaving others open.
     * Two measured presses had 537 and 335 us pulses at slot 33.
     * On release the slot-16 pulse varied from 97 to 141 us. */
    {0x4d, 6, {0.18, 0.18, 0.18, 0.18}, {{0, 6.37}, {16, 0.93}, {22, 4.75}, {33, 5.21}, {40, 1.39}, {46, 4.78}}},
    {0x4d, 6, {0.18, 0.18, 0.18, 0.18}, {{0, 6.37}, {16, 0.96}, {22, 4.72}, {33, 3.25}, {40, 1.45}, {46, 4.74}}},
    {0xcd, 6, {0.40, 0.18, 0.18, 0.18}, {{0, 6.33}, {16, 1.15}, {22, 4.68}, {29, 0.95}, {33, 5.30}, {46, 4.72}}},
    /* On V the slot-11 mark spans 333-335, 537-540 or 892 us on press.
     * The longest mark includes slot 18. The short form can look like Up.
     * Keep each observed combination of slot-11 and slot-38 widths distinct. */
    {0x2a, 5, {0.15, 0.15, 0.15}, {{0, 6.36}, {11, 5.22}, {18, 1.40}, {38, 0.95}, {46, 4.75}}},
    {0x2a, 5, {0.12, 0.12, 0.12}, {{0, 6.36}, {11, 3.24}, {18, 1.46}, {38, 0.95}, {46, 4.63}}},
    {0x2a, 5, {0.12, 0.12, 0.12}, {{0, 6.36}, {11, 3.24}, {18, 1.46}, {38, 3.27}, {46, 4.49}}},
    V_UP_PRESS(0x2a),
    V_UP_PRESS(0x28),
    {0xaa, 4, {0.15, 0.15}, {{0, 6.34}, {11, 5.23}, {38, 0.95}, {46, 4.73}}},
    {0xaa, 4, {0.12, 0.12}, {{0, 6.36}, {11, 3.21}, {38, 1.39}, {46, 4.58}}},
    {0xaa, 4, {0.12, 0.12}, {{0, 6.34}, {11, 3.25}, {38, 0.95}, {46, 4.72}}},
    /* Up can also show a 333 us mark at slot 38 on press. Its release
     * has a 757-773 us mark at slot 11 followed by 87-90 us at slot 38. */
    {0x28, 4, {0.15, 0.15}, {{0, 6.46}, {11, 8.65}, {38, 3.23}, {46, 4.76}}},
    {0xa8, 4, {0.20, 0.12}, {{0, 6.37}, {11, 7.38}, {38, 0.86}, {46, 4.72}}},
    /* B overlaps Right Alt. B's slot-27 mark measured 97 us on press and
     * 99 us on release. Right Alt's measured 87-88 us on both edges. */
    {0x32, 5, {0.12, 0.12, 0.05}, {{0, 6.35}, {11, 4.67}, {18, 0.96}, {27, 0.94}, {46, 4.77}}},
    {0xb2, 4, {0.12, 0.05}, {{0, 6.35}, {11, 4.66}, {27, 0.96}, {46, 4.66}}},
    /* W and Delete share the model's pulse starts on both edges. */
    {0x1d, 5, {0.18, 0.18, 0.18}, {{0, 6.37}, {17, 2.69}, {22, 5.73}, {33, 3.24}, {46, 4.51}}},
    {0x9d, 5, {0.18, 0.18, 0.18}, {{0, 6.38}, {17, 1.28}, {22, 5.64}, {33, 3.35}, {46, 4.71}}},
    /* Only R's press splits the mark at slot 33. Right and Y both span
     * the gap, but Right's slot-18 pulse was 149 us and Y's was 93-99 us. */
    {0x2d, 6, {0.18, 0.18, 0.18, 0.18}, {{0, 6.37}, {18, 1.53}, {22, 6.62}, {33, 3.22}, {38, 3.30}, {46, 4.48}}},
    {0x2f, 5, {0.15, 0.15, 0.15}, {{0, 6.39}, {18, 1.45}, {22, 6.68}, {33, 8.58}, {46, 4.78}}},
    {0x35, 5, {0.18, 0.18, 0.18}, {{0, 6.35}, {18, 0.96}, {22, 6.73}, {33, 8.44}, {46, 4.50}}},
    R_RIGHT_Y_RELEASE(0xad),
    R_RIGHT_Y_RELEASE(0xaf),
    R_RIGHT_Y_RELEASE(0xb5),
    /* A split Y release has separate four-slot runs at slots 22 and 27.
     * The mixed-gap model fits Y and unassigned 0xb7. The measured Y
     * press corroborates this release when resolving a pending tap. */
    {0xb5, 5, {0.18, 0.18, 0.18}, {{0, 6.36}, {22, 3.23}, {27, 3.30}, {33, 6.60}, {46, 4.70}}},
    /* 5 and 6 share pulse positions. The slot-18 press widths were 148 us
     * for 5 and 96-98 us for 6. On release, 6 varied from 455 to 484 us
     * at slot 35 but stayed within 681-684 us at slot 24 (5: 493, 673 us). */
    {0x2e, 6, {0.12, 0.12, 0.12, 0.12}, {{0, 6.37}, {11, 1.32}, {18, 1.44}, {24, 4.71}, {35, 6.66}, {46, 4.76}}},
    {0xae, 5, {0.12, 0.12, 0.095}, {{0, 6.36}, {11, 1.31}, {24, 6.52}, {35, 4.805}, {46, 4.71}}},
    {0x36, 6, {0.12, 0.12, 0.12, 0.12}, {{0, 6.36}, {11, 1.30}, {18, 0.95}, {24, 4.78}, {35, 6.48}, {46, 4.48}}},
    {0xb6, 5, {0.12, 0.065, 0.19}, {{0, 6.35}, {11, 1.30}, {24, 6.615}, {35, 4.55}, {46, 4.69}}},
    /* Comma, slash and apostrophe share the predicted geometry. The short
     * marks at slots 40 (press) and 29 (release) measured 147/97 us on
     * comma and 93-98/153-161 us on apostrophe. Require both edges. */
    {0x48, 4, {0.12, 0.08}, {{0, 6.34}, {11, 8.58}, {40, 1.39}, {46, 4.79}}},
    {0xc8, 4, {0.12, 0.12}, {{0, 6.38}, {11, 6.67}, {29, 0.94}, {46, 4.74}}},
    /* Slash presses measured 155-161 us at slot 40. Keep that window
     * separate from comma's: their joined releases can look identical.
     * The receiver can also split the long slot-11 mark at slot 16 on
     * either edge. Split releases had a 98-107 or 140-144 us slot-29 mark. */
    {0x4a, 4, {0.08, 0.08}, {{0, 6.36}, {11, 8.56}, {40, 1.56}, {46, 4.75}}},
    {0x4a, 5, {0.18, 0.10, 0.05}, {{0, 6.36}, {11, 3.12}, {16, 3.32}, {40, 1.54}, {46, 4.75}}},
    {0xca, 4, {0.18, 0.18}, {{0, 6.37}, {11, 6.67}, {29, 0.94}, {46, 4.72}}},
    {0xca, 5, {0.12, 0.10, 0.08}, {{0, 6.38}, {11, 3.22}, {16, 1.32}, {29, 1.00}, {46, 4.70}}},
    {0xca, 5, {0.12, 0.10, 0.08}, {{0, 6.38}, {11, 3.22}, {16, 1.32}, {29, 1.38}, {46, 4.70}}},
    {0x52, 4, {0.10, 0.10}, {{0, 6.36}, {11, 8.49}, {40, 0.93}, {46, 4.66}}},
    {0xd2, 4, {0.10, 0.10}, {{0, 6.38}, {11, 6.54}, {29, 1.52}, {46, 4.69}}},
    /* Equals exhibits mixed bridging that also fits unassigned scan 0x57. */
    {0x55, 5, {0.18, 0.18, 0.18}, {{0, 6.35}, {22, 5.29}, {33, 4.66}, {40, 0.95}, {46, 4.50}}},
    {0xd5, 5, {0.18, 0.18, 0.18}, {{0, 6.37}, {22, 3.22}, {29, 1.42}, {33, 4.71}, {46, 4.47}}},
};

static bool matches_capture(const struct mark *marks, unsigned int count,
                            const struct captured_frame *reference)
{
    if (count != reference->count)
        return false;
    for (unsigned int i = 0; i < count; ++i) {
        /* The header and trailer widths vary more between frames. */
        double width_tolerance = i == 0 || i + 1 == count ? 0.40 : reference->interior_tolerance[i - 1];
        if (!near(marks[i].start, reference->marks[i].start, 0.30) ||
            !near(marks[i].width, reference->marks[i].width, width_tolerance))
            return false;
    }
    return true;
}

enum gap_handling { BREAK_AT_GAP, BRIDGE_GAPS, BRIDGE_TO_WIDTH };

static double minimum_width(unsigned int run, uint8_t raw, unsigned int slot)
{
    if (run != 2)
        return run - 0.81;
    /* Measured two-flash pulses: 78 us on 2 up, 84-88 us on U/7/8 down,
     * 87-89 us on K/I up, and 90 us on ] down. Unassigned 0x3f and 0xc0
     * share the pulse patterns of 7 down and K up, respectively. */
    if (raw == 0x9e && slot == 17)
        return 0.72;
    /* M down also had an 89 us mark at slot 18. Unassigned 0x38
     * shares this pulse pattern with M (0x3a) when gaps are bridged. */
    if (slot == 18 && (raw == 0x38 || raw == 0x3a || (raw >= 0x3c && raw <= 0x3f)))
        return 0.80;
    if (slot == 27 && (raw == 0x30 || raw == 0xb0))
        return 0.80;
    /* Down's slot-28 mark measured 86-89 us. Unassigned 0x62 shares
     * its geometry when one-slot gaps are bridged. */
    if (slot == 28 && (raw == 0x60 || raw == 0x62))
        return 0.80;
    if (slot == 29 && (raw == 0xc0 || raw == 0xc2 || raw == 0xc3))
        return 0.80;
    /* Right Shift's slot-40 pulse measured 88-89 us on all five presses. */
    if (slot == 40 && (raw == 0x59 || raw == 0x5b))
        return 0.80;
    return 0.88;
}

static bool matches(uint8_t raw, const struct mark *marks, unsigned int count,
                    unsigned int minimum_run, enum gap_handling gaps)
{
    const uint8_t packet[] = {0xff, 0xc0, raw, raw ^ 0xff, raw ^ 0x67, 0xc1};
    unsigned int m = 0;
    for (unsigned int i = 0; i < sizeof(packet); ++i) {
        /* SIR flashes on a zero. Model 1 start, 8 LSB-first data, 2 stop bits. */
        unsigned int bits = 0x600u | ((unsigned int)packet[i] << 1);
        unsigned int run = 0;
        for (unsigned int b = 0; b < 11; ++b) {
            if (((bits >> b) & 1u) == 0) {
                ++run;
                continue;
            }
            if (run >= minimum_run) {
                if (m >= count)
                    return false;
                /* The measured minus release stretches a three-slot mark to
                 * 3.14 slots. Keep its window below the four-slot minimum. */
                double upper = run == 3 ? 3.18 : run + 0.11;
                /* Crossing a one-slot gap increases the run by at least two
                 * slots. Its width window cannot overlap the unbridged one. */
                bool bridge = gaps == BRIDGE_GAPS ||
                              (gaps == BRIDGE_TO_WIDTH && marks[m].width > upper);
                if (bridge && ((bits >> (b + 1)) & 1u) == 0) {
                    ++run;
                    continue;
                }
                /* The first visible run starts at slot 11, in the C0 byte. */
                unsigned int start = i * 11 + b - run - 11;
                double lower = minimum_width(run, raw, start);
                if (!near(marks[m].start, start, 0.45) ||
                    marks[m].width < lower || marks[m].width > upper)
                    return false;
                ++m;
            }
            run = 0;
        }
    }
    return m == count;
}

unsigned int ir_candidates(const struct ir_burst *burst, uint8_t masks[256])
{
    memset(masks, 0, 256);
    if (burst->count < 3 || (burst->count & 1u) == 0 || burst->count > IR_MAX_TIMINGS)
        return 0;

    struct mark marks[(IR_MAX_TIMINGS + 1) / 2];
    unsigned int count = 0;
    double elapsed = 0;
    for (unsigned int i = 0; i < burst->count; ++i) {
        if (burst->us[i] == 0)
            return 0;
        if ((i & 1u) == 0)
            marks[count++] = (struct mark){elapsed, burst->us[i]};
        elapsed += burst->us[i];
    }

    /* C0 and C1 give two fixed landmarks 46 slots apart. */
    double bit_us = marks[count - 1].start / 46.0;
    if (!near(bit_us, 103.0, 5.0))
        return 0;
    for (unsigned int i = 0; i < count; ++i) {
        marks[i].start /= bit_us;
        marks[i].width /= bit_us;
    }

    for (size_t i = 0; i < sizeof(captured_frames) / sizeof(captured_frames[0]); ++i) {
        if (matches_capture(marks, count, &captured_frames[i]))
            masks[captured_frames[i].raw] = IR_CAPTURE_PAIR;
    }

    unsigned int found = 0;
    for (unsigned int raw = 0; raw < 256; ++raw) {
        /* The complete recorded B shapes distinguish B from the broader
         * Right Alt prediction, including when both keys are held together. */
        if ((raw == 0x30 && (masks[0x32] & IR_CAPTURE_PAIR)) ||
            (raw == 0xb0 && (masks[0xb2] & IR_CAPTURE_PAIR)))
            continue;
        if (matches((uint8_t)raw, marks, count, 2, BREAK_AT_GAP))
            masks[raw] |= IR_RUN_TWO;
        if (matches((uint8_t)raw, marks, count, 3, BREAK_AT_GAP))
            masks[raw] |= IR_RUN_THREE;
        if (matches((uint8_t)raw, marks, count, 2, BRIDGE_GAPS))
            masks[raw] |= IR_JOINED_RUNS;
        if (masks[raw] != 0)
            ++found;
    }
    if (found)
        return found;

    int candidate = -1;
    for (int raw = 0; raw < 256; ++raw) {
        if (matches((uint8_t)raw, marks, count, 2, BRIDGE_TO_WIDTH)) {
            if (candidate >= 0)
                return 0;
            candidate = raw;
        }
    }
    if (candidate < 0)
        return 0;
    masks[candidate] = IR_MIXED_RUNS;
    return 1;
}

bool ir_models_compatible(uint8_t down, uint8_t up)
{
    const uint8_t two_flash = IR_RUN_TWO | IR_JOINED_RUNS;
    return (down & up) ||
           ((down & IR_MIXED_RUNS) && (up & two_flash)) ||
           ((up & IR_MIXED_RUNS) && (down & two_flash));
}
