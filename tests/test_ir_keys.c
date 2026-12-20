#include "ir_keys.h"
#include "ir_decode.h"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct event {
    unsigned int code;
    int value;
};

struct trace {
    struct event log[32];
    unsigned int count;
    unsigned int fail_code;
};

static void check(bool passed, const char *reason)
{
    if (!passed) {
        fprintf(stderr, "ir_keys: %s\n", reason);
        exit(EXIT_FAILURE);
    }
}

static int record(void *ctx, unsigned int code, int value)
{
    struct trace *trace = ctx;
    check(trace->count < 32, "unexpected event count");
    trace->log[trace->count++] = (struct event){code, value};
    if (trace->fail_code == code) {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int feed(struct ir_keys *keys, struct trace *trace, unsigned int raw)
{
    uint8_t masks[256] = {0};
    masks[raw] = IR_LEARNED;
    return ir_keys_feed(keys, masks, record, trace);
}

static void expect(struct trace *trace, const struct event *events, unsigned int count)
{
    check(trace->count == count, "incorrect emitted event count");
    for (unsigned int i = 0; i < count; ++i)
        check(trace->log[i].code == events[i].code && trace->log[i].value == events[i].value,
              "incorrect key transition");
    trace->count = 0;
}

static int feed_burst(struct ir_keys *keys, struct trace *trace, const struct ir_burst *burst)
{
    uint8_t masks[256];
    ir_candidates(burst, masks);
    return ir_keys_feed(keys, masks, record, trace);
}

static void check_enter_capture(void)
{
    /* Six frames from typing "ls" and Enter on the Palm, in order. */
    struct ir_burst frames[] = {
        {11, {656, 974, 361, 273, 477, 670, 275, 428, 158, 468, 465}},
        {11, {655, 976, 160, 478, 472, 241, 99, 320, 282, 1061, 486}},
        {9, {660, 1085, 282, 238, 592, 550, 277, 1056, 470}},
        {9, {654, 1088, 97, 430, 584, 550, 255, 1086, 487}},
        {9, {655, 477, 335, 1200, 359, 1102, 88, 524, 490}},
        {7, {657, 477, 330, 1213, 489, 1584, 460}},
    };
    struct ir_keys keys = {0};
    struct trace trace = {0};
    for (unsigned int i = 0; i < 6; ++i)
        feed_burst(&keys, &trace, &frames[i]);
    expect(&trace, (struct event[]){{KEY_L, 1}, {KEY_L, 0}, {KEY_S, 1}, {KEY_S, 0},
                                   {KEY_ENTER, 1}, {KEY_ENTER, 0}}, 6);
    check(!ir_keys_active(&keys), "captured Enter stayed down");
    check(feed_burst(&keys, &trace, &frames[5]) == 0 && !trace.count,
          "shared release typed an extra Enter");

    /* Four microseconds of jitter brings the short mark back inside the
     * general model. Both Caps Lock and Enter are now predicted. */
    frames[4].us[6] += 4;
    frames[4].us[7] -= 4;
    uint8_t masks[256];
    ir_candidates(&frames[4], masks);
    check(masks[0x58] && masks[0x5a], "expected two possible press codes");
    feed_burst(&keys, &trace, &frames[4]);
    check(!trace.count, "Enter emitted before confirming the shared release");
    feed_burst(&keys, &trace, &frames[5]);
    expect(&trace, (struct event[]){{KEY_ENTER, 1}, {KEY_ENTER, 0}}, 2);

    /* A second Enter tap had a 132 us pulse where the first had 88 us. */
    const struct ir_burst second_down = {9, {655, 477, 334, 1203, 358, 1100, 132, 480, 489}};
    const struct ir_burst second_up = {7, {655, 477, 330, 1213, 487, 1585, 460}};
    feed_burst(&keys, &trace, &second_down);
    check(!trace.count, "second Enter press emitted before release");
    feed_burst(&keys, &trace, &second_up);
    expect(&trace, (struct event[]){{KEY_ENTER, 1}, {KEY_ENTER, 0}}, 2);
    feed_burst(&keys, &trace, &second_up);
    check(!trace.count && !ir_keys_active(&keys), "repeated Enter release typed a key");

    /* Enter presses with no visible pulse at slot 40. Two captures also
     * have a shorter pulse at slot 11 or slot 26. */
    const struct ir_burst four_pulse_down[] = {
        {7, {654, 478, 331, 1197, 365, 1711, 470}},
        {7, {654, 477, 335, 1190, 373, 1704, 498}},
        {7, {658, 477, 84, 1442, 367, 1709, 496}},
        {7, {654, 478, 330, 1198, 123, 1954, 472}},
    };
    for (size_t i = 0; i < sizeof(four_pulse_down) / sizeof(four_pulse_down[0]); ++i) {
        feed_burst(&keys, &trace, &four_pulse_down[i]);
        feed_burst(&keys, &trace, &four_pulse_down[i]);
        check(!trace.count, "repeated four-pulse Enter press emitted before release");
        feed_burst(&keys, &trace, &second_up);
        expect(&trace, (struct event[]){{KEY_ENTER, 1}, {KEY_ENTER, 0}}, 2);
        check(!ir_keys_active(&keys), "four-pulse Enter stayed active after release");
    }

    /* This release still fits the shared model but misses the measured
     * interior width. No basis remains for picking either tap. */
    struct ir_burst other_release = frames[5];
    other_release.us[2] += 25;
    other_release.us[3] -= 25;
    ir_candidates(&other_release, masks);
    check(masks[0xd8] && masks[0xda] && !(masks[0xda] & IR_CAPTURE_PAIR),
          "expected a model-only shared release");
    feed_burst(&keys, &trace, &frames[4]);
    feed_burst(&keys, &trace, &other_release);
    feed_burst(&keys, &trace, &second_down);
    feed_burst(&keys, &trace, &other_release);
    feed_burst(&keys, &trace, &four_pulse_down[0]);
    feed_burst(&keys, &trace, &other_release);
    check(!trace.count && !ir_keys_active(&keys), "guessed between unmatched pairs");

    /* A real held Caps Lock or M retains ownership of its own release. */
    for (unsigned int i = 0; i < 2; ++i) {
        unsigned int raw = i ? 0x3a : 0x58;
        unsigned int code = i ? KEY_M : KEY_CAPSLOCK;
        const struct ir_burst *releases[] = {&frames[5], &second_up};
        for (size_t j = 0; j < sizeof(releases) / sizeof(releases[0]); ++j) {
            feed(&keys, &trace, raw);
            feed_burst(&keys, &trace, releases[j]);
            expect(&trace, (struct event[]){{code, 1}, {code, 0}}, 2);
        }
    }
}

static void check_pwd_capture(void)
{
    const struct ir_burst p_down = {11, {656, 986, 96, 528, 489, 657, 537, 175, 143, 472, 492}};
    const struct ir_burst p_up = {11, {652, 986, 97, 532, 482, 231, 98, 321, 546, 796, 486}};
    const struct ir_burst w_down = {9, {657, 1095, 277, 238, 591, 554, 334, 998, 465}};
    const struct ir_burst w_up = {9, {658, 1093, 132, 390, 582, 550, 346, 995, 486}};
    const struct ir_burst d_down = {9, {656, 780, 589, 242, 280, 863, 881, 453, 465}};
    const struct ir_burst d_up = {9, {657, 779, 485, 352, 275, 857, 693, 648, 488}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    feed_burst(&keys, &trace, &p_down);
    check(!trace.count, "P emitted before release");
    feed_burst(&keys, &trace, &p_up);
    feed_burst(&keys, &trace, &w_down);
    check(trace.count == 2, "W/Delete emitted before release");
    feed_burst(&keys, &trace, &w_up);
    feed_burst(&keys, &trace, &d_down);
    feed_burst(&keys, &trace, &d_up);
    expect(&trace, (struct event[]){{KEY_P, 1}, {KEY_P, 0}, {KEY_W, 1}, {KEY_W, 0},
                                   {KEY_D, 1}, {KEY_D, 0}}, 6);
    check(!ir_keys_active(&keys), "pwd left a held or pending key");

    /* No tap from a mismatched release or from its repetition. */
    feed_burst(&keys, &trace, &p_down);
    feed_burst(&keys, &trace, &w_up);
    feed_burst(&keys, &trace, &w_up);
    check(!trace.count && !ir_keys_active(&keys), "unpaired release typed a key");

    struct ir_burst noisy_press = w_down, noisy_release = w_up;
    noisy_press.us[6] += 8;
    noisy_press.us[7] -= 8;
    noisy_release.us[6] -= 8;
    noisy_release.us[7] += 8;
    feed_burst(&keys, &trace, &noisy_press);
    feed_burst(&keys, &trace, &noisy_release);
    expect(&trace, (struct event[]){{KEY_W, 1}, {KEY_W, 0}}, 2);

    /* This wider pulse still fits W and Delete, but does not confirm the
     * labelled W release. Neither key should be typed on this evidence. */
    struct ir_burst other_release = w_up;
    other_release.us[6] += 25;
    other_release.us[7] -= 25;
    uint8_t masks[256];
    ir_candidates(&other_release, masks);
    check(masks[0x9d] && masks[0x9f] && !(masks[0x9d] & IR_CAPTURE_PAIR),
          "expected a model-only W/Delete release");
    feed_burst(&keys, &trace, &w_down);
    feed_burst(&keys, &trace, &other_release);
    check(!trace.count && !ir_keys_active(&keys), "guessed between W and Delete");

    feed(&keys, &trace, 0x1f);
    feed_burst(&keys, &trace, &w_up);
    expect(&trace, (struct event[]){{KEY_DELETE, 1}, {KEY_DELETE, 0}}, 2);
}

static void check_ry_pairing(void)
{
    const struct ir_burst r_down = {11, {657, 1184, 158, 267, 683, 463, 332, 176, 340, 484, 462}};
    const struct ir_burst r_up = {7, {658, 1616, 871, 263, 694, 646, 486}};
    const struct ir_burst y_down = {9, {655, 1191, 99, 319, 694, 453, 870, 462, 464}};
    const struct ir_burst y_up = {7, {657, 1619, 881, 251, 682, 658, 487}};
    const struct ir_burst right_down = {9, {659, 1185, 149, 275, 689, 455, 884, 446, 493}};
    const struct ir_burst right_up = {7, {658, 1619, 875, 258, 693, 648, 488}};
    const struct ir_burst seven_up = {7, {658, 1617, 881, 251, 344, 998, 461}};
    struct ir_keys keys = {0};
    struct trace trace = {0};

    /* Swapping the two nearly identical releases must preserve the letter
     * identified by its press, even when the press/release order is Y, R. */
    feed_burst(&keys, &trace, &y_down);
    check(!trace.count, "shared Y press emitted before release");
    feed_burst(&keys, &trace, &r_up);
    expect(&trace, (struct event[]){{KEY_Y, 1}, {KEY_Y, 0}}, 2);
    feed_burst(&keys, &trace, &r_down);
    check(!trace.count, "shared R press emitted before release");
    feed_burst(&keys, &trace, &y_up);
    expect(&trace, (struct event[]){{KEY_R, 1}, {KEY_R, 0}}, 2);

    /* Right shares its release shape with both letters. Each press still
     * identifies the correct key when confirmed by that shared release. */
    feed_burst(&keys, &trace, &right_down);
    check(!trace.count, "shared Right press emitted before release");
    feed_burst(&keys, &trace, &r_up);
    expect(&trace, (struct event[]){{KEY_RIGHT, 1}, {KEY_RIGHT, 0}}, 2);
    feed_burst(&keys, &trace, &y_down);
    feed_burst(&keys, &trace, &right_up);
    expect(&trace, (struct event[]){{KEY_Y, 1}, {KEY_Y, 0}}, 2);
    feed_burst(&keys, &trace, &r_down);
    feed_burst(&keys, &trace, &right_up);
    expect(&trace, (struct event[]){{KEY_R, 1}, {KEY_R, 0}}, 2);

    /* A longer slot-33 pulse fits the R/Right/Y wire model but misses Y's
     * labelled press. A matching release alone cannot choose the letter. */
    struct ir_burst other_down = y_down;
    other_down.us[6] += 45;
    other_down.us[7] -= 45;
    uint8_t masks[256];
    ir_candidates(&other_down, masks);
    check(masks[0x2d] && masks[0x2f] && masks[0x35] && !(masks[0x35] & IR_CAPTURE_PAIR),
          "expected a model-only R/Right/Y press");
    feed_burst(&keys, &trace, &other_down);
    feed_burst(&keys, &trace, &y_up);
    check(!trace.count && !ir_keys_active(&keys), "guessed between R, Right and Y");

    feed_burst(&keys, &trace, &r_down);
    feed_burst(&keys, &trace, &seven_up);
    feed_burst(&keys, &trace, &r_up);
    check(!trace.count && !ir_keys_active(&keys), "7 release or orphan release typed R");
    feed(&keys, &trace, 0x2f);
    feed_burst(&keys, &trace, &y_up);
    expect(&trace, (struct event[]){{KEY_RIGHT, 1}, {KEY_RIGHT, 0}}, 2);
}

static void check_split_y_release(void)
{
    struct ir_burst down = {9, {656, 1191, 96, 321, 694, 451, 875, 455, 493}};
    const struct ir_burst up = {9, {656, 1618, 334, 176, 340, 282, 681, 660, 486}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    feed_burst(&keys, &trace, &down);
    check(!trace.count, "Y was emitted before the split release");
    feed_burst(&keys, &trace, &up);
    expect(&trace, (struct event[]){{KEY_Y, 1}, {KEY_Y, 0}}, 2);

    /* A model-only R/Right/Y press cannot establish a measured Y pair. */
    down.us[6] += 40;
    down.us[7] -= 40;
    feed_burst(&keys, &trace, &down);
    feed_burst(&keys, &trace, &up);
    feed_burst(&keys, &trace, &up);
    check(!trace.count && !ir_keys_active(&keys), "unconfirmed split release typed a key");

    feed(&keys, &trace, 0x2f);
    feed_burst(&keys, &trace, &up);
    expect(&trace, (struct event[]){{KEY_RIGHT, 1}}, 1);
    feed(&keys, &trace, 0xaf);
    expect(&trace, (struct event[]){{KEY_RIGHT, 0}}, 1);
}

static void check_punctuation_pairs(void)
{
    const struct ir_burst down = {7, {656, 477, 878, 2120, 93, 541, 472}};
    const struct ir_burst up = {7, {658, 476, 676, 1174, 153, 1616, 482}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    feed_burst(&keys, &trace, &down);
    check(!trace.count, "shared punctuation press emitted before release");
    feed_burst(&keys, &trace, &up);
    expect(&trace, (struct event[]){{KEY_APOSTROPHE, 1}, {KEY_APOSTROPHE, 0}}, 2);

    const struct ir_burst comma_down = {7, {653, 477, 884, 2108, 147, 470, 493}};
    const struct ir_burst comma_up = {7, {659, 475, 689, 1165, 97, 1664, 489}};
    feed_burst(&keys, &trace, &comma_down);
    check(!trace.count, "shared comma press emitted before release");
    feed_burst(&keys, &trace, &comma_up);
    expect(&trace, (struct event[]){{KEY_COMMA, 1}, {KEY_COMMA, 0}}, 2);

    /* With a joined release shared by both keys, the longer slot-40 pulse
     * on the press still distinguishes slash from comma. */
    const struct ir_burst slash_down = {7, {655, 476, 884, 2101, 159, 466, 490}};
    feed_burst(&keys, &trace, &slash_down);
    check(!trace.count, "shared slash press emitted before release");
    feed_burst(&keys, &trace, &comma_up);
    expect(&trace, (struct event[]){{KEY_SLASH, 1}, {KEY_SLASH, 0}}, 2);

    feed_burst(&keys, &trace, &comma_down);
    feed_burst(&keys, &trace, &up);
    feed_burst(&keys, &trace, &down);
    feed_burst(&keys, &trace, &comma_up);
    check(!trace.count && !ir_keys_active(&keys), "crossed comma/apostrophe edges typed a key");

    /* A held slash owns a compatible release even if it matches comma. */
    feed(&keys, &trace, 0x4a);
    feed_burst(&keys, &trace, &comma_up);
    expect(&trace, (struct event[]){{KEY_SLASH, 1}, {KEY_SLASH, 0}}, 2);

    /* Vary one interior width while keeping the following pulses in place.
     * The model still predicts all three keys. Neither half alone chooses one. */
    struct ir_burst other_down = down, other_up = up;
    other_down.us[4] += 27;
    other_down.us[5] -= 27;
    other_up.us[4] -= 23;
    other_up.us[5] += 23;
    uint8_t masks[256];
    ir_candidates(&other_down, masks);
    check(masks[0x48] && masks[0x4a] && masks[0x52] && !(masks[0x52] & IR_CAPTURE_PAIR),
          "expected a model-only punctuation press");
    ir_candidates(&other_up, masks);
    check(masks[0xc8] && masks[0xca] && masks[0xd2] && !(masks[0xd2] & IR_CAPTURE_PAIR),
          "expected a model-only punctuation release");
    feed_burst(&keys, &trace, &other_down);
    feed_burst(&keys, &trace, &up);
    feed_burst(&keys, &trace, &down);
    feed_burst(&keys, &trace, &other_up);
    feed_burst(&keys, &trace, &up);
    check(!trace.count && !ir_keys_active(&keys), "unconfirmed punctuation emitted a tap");
}

static void check_v_b_pairs(void)
{
    const struct ir_burst v_down = {9, {655, 477, 538, 175, 144, 1929, 98, 725, 490}};
    const struct ir_burst v_up = {7, {654, 477, 539, 2248, 98, 728, 488}};
    const struct ir_burst b_down = {9, {654, 478, 481, 231, 99, 835, 97, 1865, 492}};
    const struct ir_burst b_up = {7, {657, 477, 482, 1167, 99, 1875, 482}};
    /* Conventional two-flash predictions, with widths distinct from the taps. */
    const struct ir_burst alt_down = {9, {675, 458, 469, 252, 160, 767, 160, 1797, 469}};
    const struct ir_burst alt_up = {7, {675, 458, 469, 1179, 160, 1797, 469}};
    const struct ir_burst up_down = {9, {675, 458, 366, 355, 160, 1900, 160, 664, 469}};
    const struct ir_burst up_up = {7, {675, 458, 366, 2415, 160, 664, 469}};
    struct ir_keys keys = {0};
    struct trace trace = {0};

    feed_burst(&keys, &trace, &v_down);
    check(!trace.count, "shared V/Up make emitted early");
    feed_burst(&keys, &trace, &v_up);
    expect(&trace, (struct event[]){{KEY_V, 1}, {KEY_V, 0}}, 2);
    feed_burst(&keys, &trace, &b_down);
    check(!trace.count, "shared B/Alt make emitted early");
    feed_burst(&keys, &trace, &b_up);
    expect(&trace, (struct event[]){{KEY_B, 1}, {KEY_B, 0}}, 2);

    feed_burst(&keys, &trace, &v_down);
    feed_burst(&keys, &trace, &b_up);
    feed_burst(&keys, &trace, &v_up);
    feed_burst(&keys, &trace, &b_down);
    feed_burst(&keys, &trace, &alt_up);
    feed_burst(&keys, &trace, &alt_down);
    feed_burst(&keys, &trace, &b_up);
    check(!trace.count && !ir_keys_active(&keys), "mismatched bottom-row edges typed a key");

    feed_burst(&keys, &trace, &alt_down);
    feed_burst(&keys, &trace, &alt_up);
    expect(&trace, (struct event[]){{KEY_RIGHTALT, 1}, {KEY_RIGHTALT, 0}}, 2);
    feed_burst(&keys, &trace, &up_down);
    feed_burst(&keys, &trace, &up_up);
    expect(&trace, (struct event[]){{KEY_UP, 1}, {KEY_UP, 0}}, 2);

    /* A short pulse at slot 11 also fits Up. Only the matching V release
     * confirms the pending letter. An orphan release cannot type a tap. */
    const struct ir_burst short_v_down = {9, {655, 477, 335, 374, 151, 1927, 97, 726, 465}};
    const struct ir_burst short_v_up = {7, {655, 477, 331, 2455, 143, 686, 461}};
    feed_burst(&keys, &trace, &short_v_down);
    feed_burst(&keys, &trace, &up_up);
    feed_burst(&keys, &trace, &short_v_up);
    check(!trace.count && !ir_keys_active(&keys), "unconfirmed V typed an arrow or a letter");

    feed_burst(&keys, &trace, &up_down);
    expect(&trace, (struct event[]){{KEY_UP, 1}}, 1);
    feed_burst(&keys, &trace, &short_v_up);
    expect(&trace, (struct event[]){{KEY_UP, 0}}, 1);
    check(!ir_keys_active(&keys), "shared V release left Up pressed");

    feed(&keys, &trace, 0x30);
    feed_burst(&keys, &trace, &b_down);
    feed_burst(&keys, &trace, &b_up);
    expect(&trace, (struct event[]){{KEY_RIGHTALT, 1}, {KEY_B, 1}, {KEY_B, 0}}, 3);
    feed_burst(&keys, &trace, &alt_up);
    expect(&trace, (struct event[]){{KEY_RIGHTALT, 0}}, 1);
    check(!ir_keys_active(&keys), "Right Alt stayed pressed");
}

static void check_altgr_y_capture(void)
{
    const struct ir_burst alt_down[] = {
        {9, {655, 477, 484, 230, 96, 842, 87, 1871, 465}},
        {9, {657, 476, 482, 230, 98, 841, 88, 1870, 490}},
        {9, {655, 477, 482, 230, 99, 840, 88, 1871, 464}},
    };
    const struct ir_burst y_down = {9, {655, 1191, 97, 320, 694, 452, 870, 463, 464}};
    const struct ir_burst y_up = {7, {656, 1617, 883, 250, 684, 656, 489}};
    const struct ir_burst alt_up = {7, {656, 491, 469, 1170, 88, 1872, 488}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    for (size_t i = 0; i < sizeof(alt_down) / sizeof(alt_down[0]); ++i) {
        feed_burst(&keys, &trace, &alt_down[i]);
        if (i == 0)
            expect(&trace, (struct event[]){{KEY_RIGHTALT, 1}}, 1);
        check(!trace.count, "repeated AltGr press emitted a key");
    }
    feed_burst(&keys, &trace, &y_down);
    feed_burst(&keys, &trace, &y_up);
    expect(&trace, (struct event[]){{KEY_Y, 1}, {KEY_Y, 0}}, 2);
    feed_burst(&keys, &trace, &alt_up);
    expect(&trace, (struct event[]){{KEY_RIGHTALT, 0}}, 1);
    feed_burst(&keys, &trace, &alt_up);
    check(!trace.count && !ir_keys_active(&keys), "orphan AltGr release emitted a key");

    /* A B tap inside a captured AltGr hold must keep the modifier down. */
    const struct ir_burst b_down = {9, {654, 478, 481, 231, 99, 835, 97, 1865, 492}};
    const struct ir_burst b_up = {7, {657, 477, 482, 1167, 99, 1875, 482}};
    feed_burst(&keys, &trace, &alt_down[0]);
    feed_burst(&keys, &trace, &b_down);
    feed_burst(&keys, &trace, &b_up);
    feed_burst(&keys, &trace, &alt_up);
    expect(&trace, (struct event[]){{KEY_RIGHTALT, 1}, {KEY_B, 1}, {KEY_B, 0},
                                   {KEY_RIGHTALT, 0}}, 4);
    check(!ir_keys_active(&keys), "AltGr+B left a key held");
}

static void check_up_v_pairing(void)
{
    const struct ir_burst up_down = {7, {666, 465, 891, 1900, 333, 486, 491}};
    const struct ir_burst up_up = {7, {658, 488, 757, 2025, 89, 732, 487}};
    const struct ir_burst v_down = {9, {655, 477, 538, 175, 144, 1929, 98, 725, 490}};
    const struct ir_burst v_up = {7, {659, 476, 541, 2247, 97, 729, 489}};
    const struct ir_burst shared_down = {7, {657, 475, 892, 1895, 97, 722, 496}};
    const struct ir_burst model_up = {7, {675, 458, 366, 2415, 160, 664, 469}};
    struct ir_keys keys = {0};
    struct trace trace = {0};

    /* A 333 us third mark distinguishes the first Up capture. */
    feed_burst(&keys, &trace, &up_down);
    check(!trace.count, "shared Up/V press emitted before release");
    feed_burst(&keys, &trace, &v_up);
    feed_burst(&keys, &trace, &v_down);
    feed_burst(&keys, &trace, &up_up);
    feed_burst(&keys, &trace, &up_up);
    check(!trace.count && !ir_keys_active(&keys), "crossed Up/V edges or an orphan emitted a key");

    /* The seventh V press and all eight new Up presses share a shape.
     * The measured release identifies the tap. */
    feed_burst(&keys, &trace, &shared_down);
    check(!trace.count, "shared Up/V press typed before release");
    feed_burst(&keys, &trace, &up_up);
    expect(&trace, (struct event[]){{KEY_UP, 1}, {KEY_UP, 0}}, 2);
    feed_burst(&keys, &trace, &shared_down);
    feed_burst(&keys, &trace, &v_up);
    expect(&trace, (struct event[]){{KEY_V, 1}, {KEY_V, 0}}, 2);
    feed_burst(&keys, &trace, &shared_down);
    feed_burst(&keys, &trace, &model_up);
    check(!trace.count && !ir_keys_active(&keys), "model-only release resolved a shared Up/V press");

    /* A shared press while either key is already held cannot create an extra tap. */
    feed(&keys, &trace, 0x28);
    feed_burst(&keys, &trace, &up_down);
    feed_burst(&keys, &trace, &shared_down);
    feed_burst(&keys, &trace, &up_up);
    expect(&trace, (struct event[]){{KEY_UP, 1}, {KEY_UP, 0}}, 2);
    feed(&keys, &trace, 0x2a);
    feed_burst(&keys, &trace, &shared_down);
    feed_burst(&keys, &trace, &v_up);
    expect(&trace, (struct event[]){{KEY_V, 1}, {KEY_V, 0}}, 2);
    check(!ir_keys_active(&keys), "shared Up/V press left a key held");
}

static void check_cat_capture(void)
{
    /* Each entry is one physical tap, in the order received by the Cardputer. */
    static const struct {
        unsigned int code;
        struct ir_burst down, up;
    } taps[] = {
        {KEY_C, {11, {653, 677, 694, 239, 145, 1000, 133, 271, 478, 450, 464}},
                {11, {656, 677, 580, 359, 133, 998, 147, 263, 283, 648, 486}}},
        {KEY_A, {9, {657, 477, 275, 339, 277, 547, 283, 1886, 465}},
                {9, {654, 476, 277, 341, 130, 692, 285, 1887, 487}}},
        {KEY_T, {11, {653, 476, 277, 425, 165, 574, 99, 1238, 357, 474, 465}},
                {9, {658, 476, 276, 1164, 98, 1241, 156, 676, 487}}},
        {KEY_T, {11, {654, 478, 281, 420, 165, 574, 99, 1237, 359, 473, 465}},
                {9, {683, 451, 278, 1164, 98, 1240, 156, 677, 486}}},
        {KEY_T, {11, {654, 477, 277, 426, 162, 575, 98, 1238, 358, 474, 489}},
                {9, {657, 477, 278, 1164, 98, 1236, 162, 674, 489}}},
        {KEY_T, {11, {654, 476, 277, 425, 163, 575, 98, 1238, 358, 473, 490}},
                {9, {659, 477, 275, 1165, 99, 1242, 153, 678, 460}}},
        {KEY_T, {11, {654, 478, 276, 426, 162, 575, 99, 1238, 357, 476, 488}},
                {9, {658, 478, 276, 1165, 99, 1241, 154, 678, 485}}},
        {KEY_T, {11, {656, 477, 277, 424, 164, 576, 96, 1238, 359, 473, 491}},
                {9, {657, 478, 277, 1166, 98, 1240, 157, 676, 462}}},
        {KEY_T, {11, {654, 477, 278, 422, 121, 619, 97, 1237, 362, 470, 491}},
                {9, {648, 479, 275, 1164, 97, 1271, 129, 674, 486}}},
        {KEY_T, {11, {654, 475, 280, 420, 123, 618, 97, 1236, 356, 477, 493}},
                {9, {656, 477, 276, 1165, 99, 1242, 153, 679, 485}}},
    };
    struct ir_keys keys = {0};
    struct trace trace = {0};
    for (size_t i = 0; i < sizeof(taps) / sizeof(taps[0]); ++i) {
        feed_burst(&keys, &trace, &taps[i].down);
        feed_burst(&keys, &trace, &taps[i].up);
        expect(&trace, (struct event[]){{taps[i].code, 1}, {taps[i].code, 0}}, 2);
        check(!ir_keys_active(&keys), "captured cat key stayed active");
    }

    /* A repeated make with the same held T still yields just one tap. */
    const struct ir_burst *t_down = &taps[2].down, *t_up = &taps[2].up;
    feed_burst(&keys, &trace, t_down);
    feed_burst(&keys, &trace, t_down);
    feed_burst(&keys, &trace, t_up);
    expect(&trace, (struct event[]){{KEY_T, 1}, {KEY_T, 0}}, 2);
    check(feed_burst(&keys, &trace, t_up) == 0 && !trace.count && !ir_keys_active(&keys),
          "orphan T release produced a tap");
}

static void check_capture(const char *path, const unsigned int *expected_codes, size_t count)
{
    struct ir_keys keys = {0};
    struct trace trace = {0};
    FILE *capture = fopen(path, "r");
    if (!capture) {
        perror(path);
        exit(EXIT_FAILURE);
    }

    char line[256];
    size_t frames = 0;
    while (fgets(line, sizeof(line), capture)) {
        if (line[0] == '#')
            continue;
        char name[16], edge[8];
        unsigned int code;
        int pos;
        check(sscanf(line, "%15s %u %7s %n", name, &code, edge, &pos) == 3,
              "invalid frame label");
        bool press = frames % 2 == 0;
        bool repeat = !press && strcmp(edge, "repeat") == 0;
        check(frames / 2 < count && code == expected_codes[frames / 2] &&
              (repeat || strcmp(edge, press ? "down" : "up") == 0), "incorrect key or edge order");

        struct ir_burst burst = {0};
        unsigned int us;
        int consumed;
        while (sscanf(line + pos, "%u %n", &us, &consumed) == 1) {
            check(us && burst.count < IR_MAX_TIMINGS, "invalid duration");
            burst.us[burst.count++] = us;
            pos += consumed;
        }
        check(line[pos] == '\0' && burst.count % 2 == 1, "invalid timings");
        unsigned int prior_events = trace.count;
        feed_burst(&keys, &trace, &burst);
        if (repeat) {
            check(trace.count == prior_events && ir_keys_active(&keys),
                  "repeated press emitted an event or lost the held key");
            continue;
        }
        if (press) {
            if (code == KEY_U)
                check(trace.count == 1, "U press did not emit before its release");
            if (code == KEY_M)
                check(trace.count == 1, "M press did not emit before its release");
            if (code == KEY_V || code == KEY_UP)
                check(trace.count == 0, "ambiguous Up/V press emitted before its release");
            if (code == KEY_DOWN)
                check(trace.count == 1, "Down press did not emit before its release");
            if (code == KEY_RIGHTSHIFT)
                check(trace.count == 1, "Right Shift press did not emit before its release");
            if (code == KEY_RIGHTALT)
                check(trace.count == 1, "AltGr press did not emit before its release");
            if (code == KEY_ENTER || code == KEY_SLASH)
                check(trace.count == 0, "key emitted before its confirming release");
            check(trace.count == 0 || (trace.count == 1 && trace.log[0].code == code &&
                                        trace.log[0].value == 1), "wrong press");
        } else {
            if (trace.count != 2 || ir_keys_active(&keys)) {
                fprintf(stderr, "%s: tap %zu (%s) did not complete\n", path, frames / 2 + 1, name);
                exit(EXIT_FAILURE);
            }
            expect(&trace, (struct event[]){{code, 1}, {code, 0}}, 2);
            if (code == KEY_ENTER || code == KEY_SLASH || code == KEY_M) {
                struct ir_keys idle = {0};
                feed_burst(&idle, &trace, &burst);
                check(!trace.count && !ir_keys_active(&idle), "unpaired release typed a key");
            }
        }
        ++frames;
    }
    check(!ferror(capture) && frames == 2 * count, "incomplete capture fixture");
    fclose(capture);
}

static void check_leading_u_release(void)
{
    const struct ir_burst release = {7, {655, 478, 277, 1167, 554, 1616, 486}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    check(feed_burst(&keys, &trace, &release) == 0 && !trace.count &&
          !ir_keys_active(&keys), "unpaired U release emitted a key");
    /* The log began with U already held. Its first frame released that key. */
    feed(&keys, &trace, 0x3c);
    feed_burst(&keys, &trace, &release);
    expect(&trace, (struct event[]){{KEY_U, 1}, {KEY_U, 0}}, 2);
    check(!ir_keys_active(&keys), "leading U release left a key down");
}

static void check_x_k_pairing(void)
{
    const struct ir_burst down = {7, {656, 478, 883, 1795, 493, 439, 492}};
    const struct ir_burst k_up = {9, {658, 477, 688, 1172, 87, 723, 368, 575, 487}};
    /* Modelled X release, with joined runs at 103 us per bit. */
    const struct ir_burst x_up = {7, {675, 458, 778, 1900, 263, 664, 469}};
    struct ir_keys keys = {0};
    struct trace trace = {0};
    feed_burst(&keys, &trace, &down);
    check(!trace.count, "shared X/K press typed before release");
    feed_burst(&keys, &trace, &x_up);
    expect(&trace, (struct event[]){{KEY_X, 1}, {KEY_X, 0}}, 2);
    feed_burst(&keys, &trace, &k_up);
    check(!trace.count && !ir_keys_active(&keys), "unpaired K release typed a key");
}

int main(int argc, char **argv)
{
    static const unsigned int row[] = {
        KEY_GRAVE, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7,
        KEY_8, KEY_9, KEY_0, KEY_MINUS, KEY_EQUAL, KEY_BACKSPACE
    };
    static const unsigned int six[] = {KEY_6, KEY_6, KEY_6, KEY_6, KEY_6};
    static const unsigned int repeat_u[] = {KEY_U, KEY_U, KEY_U, KEY_U, KEY_U, KEY_U};
    static const unsigned int repeat_k[] = {KEY_K, KEY_K, KEY_K, KEY_K, KEY_K, KEY_K, KEY_K, KEY_K};
    static const unsigned int repeat_m[] = {
        KEY_M, KEY_M, KEY_M, KEY_M, KEY_M, KEY_M, KEY_M, KEY_M, KEY_M
    };
    static const unsigned int repeat_enter[] = {
        KEY_ENTER, KEY_ENTER, KEY_ENTER, KEY_ENTER, KEY_ENTER, KEY_ENTER, KEY_ENTER, KEY_ENTER
    };
    static const unsigned int repeat_slash[] = {
        KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH,
        KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH, KEY_SLASH
    };
    static const unsigned int punctuation[] = {
        KEY_SEMICOLON, KEY_SEMICOLON, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_APOSTROPHE, KEY_APOSTROPHE
    };
    static const unsigned int bottom_row[] = {
        KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M, KEY_COMMA, KEY_DOT
    };
    static const unsigned int arrows[] = {KEY_LEFT, KEY_DOWN, KEY_RIGHT, KEY_UP};
    static const unsigned int right_shift[] = {
        KEY_RIGHTSHIFT, KEY_RIGHTSHIFT, KEY_RIGHTSHIFT, KEY_RIGHTSHIFT, KEY_RIGHTSHIFT
    };
    static const unsigned int b_altgr[] = {KEY_B, KEY_B, KEY_B, KEY_RIGHTALT, KEY_RIGHTALT, KEY_RIGHTALT};
    static const unsigned int repeat_up_down[] = {
        KEY_UP, KEY_UP, KEY_UP, KEY_UP, KEY_UP, KEY_UP, KEY_UP, KEY_UP,
        KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN,
        KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN
    };
    static const unsigned int repeat_v[] = {
        KEY_V, KEY_V, KEY_V, KEY_V, KEY_V, KEY_V, KEY_V, KEY_V, KEY_V
    };
    static const unsigned int repeat_yiop[] = {
        KEY_Y, KEY_Y, KEY_Y, KEY_I, KEY_I, KEY_I, KEY_O, KEY_O, KEY_O, KEY_P, KEY_P, KEY_P
    };
    static const unsigned int qwerty[] = {
        KEY_TAB, KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I,
        KEY_O, KEY_P, KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_BACKSLASH
    };
    if (argc >= 2)
        check_capture(argv[1], row, sizeof(row) / sizeof(row[0]));
    if (argc >= 3)
        check_capture(argv[2], six, sizeof(six) / sizeof(six[0]));
    if (argc >= 4)
        check_capture(argv[3], qwerty, sizeof(qwerty) / sizeof(qwerty[0]));
    check_leading_u_release();
    if (argc >= 5)
        check_capture(argv[4], repeat_u, sizeof(repeat_u) / sizeof(repeat_u[0]));
    if (argc >= 6)
        check_capture(argv[5], repeat_yiop, sizeof(repeat_yiop) / sizeof(repeat_yiop[0]));
    if (argc >= 7)
        check_capture(argv[6], repeat_k, sizeof(repeat_k) / sizeof(repeat_k[0]));
    if (argc >= 8)
        check_capture(argv[7], punctuation, sizeof(punctuation) / sizeof(punctuation[0]));
    if (argc >= 9)
        check_capture(argv[8], bottom_row, sizeof(bottom_row) / sizeof(bottom_row[0]));
    if (argc >= 10)
        check_capture(argv[9], repeat_v, sizeof(repeat_v) / sizeof(repeat_v[0]));
    if (argc >= 11)
        check_capture(argv[10], arrows, sizeof(arrows) / sizeof(arrows[0]));
    if (argc >= 12)
        check_capture(argv[11], repeat_up_down, sizeof(repeat_up_down) / sizeof(repeat_up_down[0]));
    if (argc >= 13)
        check_capture(argv[12], right_shift, sizeof(right_shift) / sizeof(right_shift[0]));
    if (argc >= 14)
        check_capture(argv[13], b_altgr, sizeof(b_altgr) / sizeof(b_altgr[0]));
    if (argc >= 15)
        check_capture(argv[14], repeat_enter, sizeof(repeat_enter) / sizeof(repeat_enter[0]));
    if (argc >= 16)
        check_capture(argv[15], repeat_slash, sizeof(repeat_slash) / sizeof(repeat_slash[0]));
    if (argc >= 17)
        check_capture(argv[16], repeat_m, sizeof(repeat_m) / sizeof(repeat_m[0]));
    check_x_k_pairing();
    check_enter_capture();
    check_pwd_capture();
    check_cat_capture();
    check_v_b_pairs();
    check_altgr_y_capture();
    check_up_v_pairing();
    check_punctuation_pairs();
    check_ry_pairing();
    check_split_y_release();
    struct ir_keys keys = {0};
    struct trace trace = {0};
    unsigned int physical = 0;
    for (unsigned int raw = 0; raw < 128; ++raw) {
        if (!palm_scan_name((uint8_t)raw))
            continue;
        ++physical;
        feed(&keys, &trace, raw);
        check(ir_keys_active(&keys), "mapped key did not register a press");
        feed(&keys, &trace, raw | 0x80);
        check(!ir_keys_active(&keys), "mapped key did not release");
        if (raw == 0x02) {
            check(trace.count == 0, "Fn should be consumed internally");
        } else {
            check(trace.count == 2 && trace.log[0].value == 1 &&
                  trace.log[1].value == 0 && trace.log[0].code == trace.log[1].code &&
                  palm_supports_key(trace.log[0].code), "invalid base key output");
        }
        trace.count = 0;
    }
    check(physical == 64, "US layout must cover 64 Palm keys");
    check(feed(&keys, &trace, 0x92) == 0, "orphan release counted as activity");
    check(feed(&keys, &trace, 0x12) == 1, "modifier make ignored");
    check(feed(&keys, &trace, 0x1c) == 1, "A make ignored");
    check(feed(&keys, &trace, 0x1c) == 1, "duplicate make did not refresh hold");
    check(feed(&keys, &trace, 0x9c) == 1, "A break ignored");
    check(feed(&keys, &trace, 0x92) == 1, "modifier break ignored");
    expect(&trace, (struct event[]){{KEY_LEFTSHIFT, 1}, {KEY_A, 1}, {KEY_A, 0},
                                   {KEY_LEFTSHIFT, 0}}, 4);
    check(!ir_keys_active(&keys), "chord did not release");

    check(feed(&keys, &trace, 0x02) == 1, "Fn make ignored");
    check(ir_keys_active(&keys), "Fn must arm the watchdog");
    feed(&keys, &trace, 0x16);
    feed(&keys, &trace, 0x82);
    feed(&keys, &trace, 0x96);
    expect(&trace, (struct event[]){{KEY_ESC, 1}, {KEY_ESC, 0}}, 2);

    uint8_t ab_down[256] = {[0x1c] = 2, [0x32] = 2};
    uint8_t ab_up[256] = {[0x9c] = 2, [0xb2] = 2};
    uint8_t a_up[256] = {[0x9c] = 2};
    check(ir_keys_feed(&keys, ab_down, record, &trace) == 1, "pending make ignored");
    check(ir_keys_active(&keys) && trace.count == 0, "ambiguous make emitted early");
    check(ir_keys_feed(&keys, a_up, record, &trace) == 1, "resolved pair ignored");
    expect(&trace, (struct event[]){{KEY_A, 1}, {KEY_A, 0}}, 2);
    ir_keys_feed(&keys, ab_down, record, &trace);
    check(ir_keys_feed(&keys, ab_up, record, &trace) == 0, "unresolved pair refreshed hold");
    check(!ir_keys_active(&keys) && !trace.count, "ambiguous pair emitted");

    ir_keys_feed(&keys, ab_down, record, &trace);
    a_up[0x9c] = 1; /* No common receiver model for the delayed pair. */
    ir_keys_feed(&keys, a_up, record, &trace);
    check(!trace.count && !ir_keys_active(&keys), "accepted incompatible pair");
    ir_keys_feed(&keys, ab_down, record, &trace);
    ir_keys_reset(&keys, record, &trace);
    ir_keys_feed(&keys, a_up, record, &trace);
    check(!trace.count, "expired pending make survived reset");

    feed(&keys, &trace, 0x1c);
    uint8_t mixed[256] = {[0x21] = 1, [0x9c] = 1};
    check(ir_keys_feed(&keys, mixed, record, &trace) == 0, "mixed frame refreshed hold");
    check(feed(&keys, &trace, 0x7f) == 0, "unknown key refreshed hold");
    check(trace.count == 1, "guessed a mixed press/release");
    check(ir_keys_feed(&keys, ab_up, record, &trace) == 1, "resolved release ignored");
    expect(&trace, (struct event[]){{KEY_A, 1}, {KEY_A, 0}}, 2);

    feed(&keys, &trace, 0x1c);
    feed(&keys, &trace, 0x32);
    ir_keys_feed(&keys, ab_up, record, &trace);
    check(trace.count == 2, "guessed release between two held keys");
    trace.fail_code = KEY_A;
    check(ir_keys_reset(&keys, record, &trace) == -1 && errno == EIO,
          "cleanup lost backend failure");
    expect(&trace, (struct event[]){{KEY_A, 1}, {KEY_B, 1}, {KEY_A, 0}, {KEY_B, 0}}, 4);
    check(!ir_keys_active(&keys), "reset left held input");

    puts("Palm infrared held-key tests passed");
    return 0;
}
