#include "ir_decode.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep these checks enabled in release builds. */
#endif
#include <assert.h>
#include <stdio.h>

static void check_q_and_p_captures(void)
{
    uint8_t masks[256];
    struct ir_burst q_up = {9, {655, 1083, 156, 378, 333, 801, 486, 855, 486}};
    struct ir_burst p_down = {11, {657, 985, 99, 526, 487, 658, 335, 376, 150, 471, 489}};
    const struct ir_burst p_up = {11, {660, 983, 98, 534, 481, 229, 98, 321, 542, 800, 486}};
    assert(ir_candidates(&q_up, masks) == 2 && masks[0x95] == IR_CAPTURE_PAIR && masks[0x97] == IR_RUN_TWO);
    assert(ir_candidates(&p_down, masks) == 2 && masks[0x4d] == IR_CAPTURE_PAIR && masks[0x4f] == IR_RUN_TWO);
    assert(ir_candidates(&p_up, masks) == 1 && masks[0xcd] == IR_CAPTURE_PAIR);

    /* With the same pulse positions, a width outside the reference
     * leaves only the unassigned two-flash prediction for each frame. */
    q_up.us[4] += 28;
    q_up.us[5] -= 28;
    assert(ir_candidates(&q_up, masks) == 1 && masks[0x97] == IR_RUN_TWO);
    p_down.us[6] += 40;
    p_down.us[7] -= 40;
    assert(ir_candidates(&p_down, masks) == 1 && masks[0x4f] == IR_RUN_TWO);
}

static void check_slot_18_width_limit(void)
{
    uint8_t masks[256];
    /* At the measured bit rate 83 us is just above the slot-18 minimum. */
    struct ir_burst u = {9, {681, 451, 275, 445, 83, 636, 357, 1812, 489}};
    assert(ir_candidates(&u, masks) == 1 && masks[0x3c] == (IR_RUN_TWO | IR_JOINED_RUNS));
    --u.us[4];
    ++u.us[5]; /* Preserve subsequent pulse starts. */
    assert(ir_candidates(&u, masks) == 0);

    /* M's 89 us mark also fits the unassigned byte with the same joined runs. */
    struct ir_burst m = {9, {655, 479, 338, 381, 89, 720, 296, 1783, 493}};
    assert(ir_candidates(&m, masks) == 2 && masks[0x38] == (IR_RUN_TWO | IR_JOINED_RUNS) &&
           masks[0x3a] == IR_JOINED_RUNS);
    m.us[4] -= 7;
    m.us[5] += 7;
    assert(ir_candidates(&m, masks) == 0);
}

static void check_i_and_p_releases(void)
{
    uint8_t masks[256];
    struct ir_burst i_up = {11, {656, 780, 359, 477, 279, 440, 88, 326, 785, 557, 487}};
    struct ir_burst p_up = {11, {659, 985, 141, 488, 482, 230, 99, 320, 541, 802, 484}};
    assert(ir_candidates(&i_up, masks) == 1 && masks[0xc3] == IR_JOINED_RUNS);
    assert(ir_candidates(&p_up, masks) == 1 && masks[0xcd] == IR_CAPTURE_PAIR);

    /* Keep subsequent starts fixed while moving one mark past its bound. */
    i_up.us[6] -= 6;
    i_up.us[7] += 6;
    assert(ir_candidates(&i_up, masks) == 0);
    p_up.us[2] += 24;
    p_up.us[3] -= 24;
    assert(ir_candidates(&p_up, masks) == 0);
}

static void check_right_bracket(void)
{
    uint8_t masks[256];
    struct ir_burst down = {9, {654, 1613, 784, 358, 272, 444, 90, 519, 494}};
    const struct ir_burst up = {7, {653, 1623, 890, 239, 278, 1063, 460}};
    assert(ir_candidates(&down, masks) == 1 && masks[0x5b] == IR_JOINED_RUNS);
    assert(ir_candidates(&up, masks) == 2 && masks[0xbb] && masks[0xdb]);

    /* At this bit rate 83 us meets the slot-40 lower bound and 82 us does not. */
    down.us[6] -= 7;
    down.us[7] += 7;
    assert(ir_candidates(&down, masks) == 1 && masks[0x5b] == IR_JOINED_RUNS);
    --down.us[6];
    ++down.us[7];
    assert(ir_candidates(&down, masks) == 0);
}

static void check_k_release(void)
{
    uint8_t masks[256];
    struct ir_burst up = {9, {658, 477, 688, 1172, 87, 723, 368, 575, 487}};
    /* K and unassigned 0xc0 share this release. X has no pulse at slot 29. */
    assert(ir_candidates(&up, masks) == 2 &&
           masks[0xc0] == IR_JOINED_RUNS && masks[0xc2] == IR_JOINED_RUNS);
    up.us[4] -= 5;
    up.us[5] += 5; /* 82 us is below the limit at the same bit rate. */
    assert(ir_candidates(&up, masks) == 0);
}

static void check_first_row(void)
{
    uint8_t masks[256];
    struct ir_burst two_up = {11, {656, 476, 132, 492, 78, 635, 380, 757, 146, 995, 479}};
    struct ir_burst seven = {9, {658, 1196, 88, 324, 694, 451, 333, 1001, 464}};
    struct ir_burst eight = {11, {657, 477, 134, 583, 88, 523, 495, 652, 149, 983, 491}};
    assert(ir_candidates(&two_up, masks) == 1 && masks[0x9e]);
    assert(ir_candidates(&seven, masks) == 2 && masks[0x3d] && masks[0x3f]);
    assert(ir_candidates(&eight, masks) == 1 && masks[0x3e]);
    two_up.us[4] -= 8;
    two_up.us[5] += 8;
    assert(ir_candidates(&two_up, masks) == 0);

    struct ir_burst five_down = {11, {656, 476, 136, 576, 148, 471, 485, 659, 686, 447, 491}};
    struct ir_burst five_up = {9, {656, 476, 135, 1203, 673, 462, 493, 648, 486}};
    struct ir_burst six_down = {11, {656, 477, 134, 578, 98, 522, 493, 651, 668, 466, 462}};
    struct ir_burst six_up = {9, {655, 477, 134, 1205, 681, 455, 455, 685, 484}};
    const uint8_t labelled = IR_JOINED_RUNS | IR_CAPTURE_PAIR;
    assert(ir_candidates(&five_down, masks) == 2 && masks[0x2e] == labelled && masks[0x36] == IR_JOINED_RUNS);
    assert(ir_candidates(&six_down, masks) == 2 && masks[0x36] == labelled && masks[0x2e] == IR_JOINED_RUNS);
    assert(ir_candidates(&five_up, masks) == 2 && masks[0xae] == labelled && masks[0xb6] == IR_JOINED_RUNS);
    assert(ir_candidates(&six_up, masks) == 2 && masks[0xb6] == labelled && masks[0xae] == IR_JOINED_RUNS);

    /* A slot-18 make midway between the observed widths remains ambiguous. */
    five_down.us[4] -= 25;
    five_down.us[5] += 25;
    assert(ir_candidates(&five_down, masks) == 2 &&
           masks[0x2e] == IR_JOINED_RUNS && masks[0x36] == IR_JOINED_RUNS);
    /* A 474 us pulse at slot 35 is plausible for 6, but slot 24 still fits 5. */
    five_up.us[6] -= 19;
    five_up.us[7] += 19;
    assert(ir_candidates(&five_up, masks) == 2 &&
           masks[0xae] == IR_JOINED_RUNS && masks[0xb6] == IR_JOINED_RUNS);
    six_up.us[6] += 19;
    six_up.us[7] -= 19;
    assert(ir_candidates(&six_up, masks) == 2 && masks[0xb6] == labelled && masks[0xae] == IR_JOINED_RUNS);

    const struct ir_burst equal_down = {9, {654, 1612, 545, 600, 480, 231, 98, 520, 464}};
    const struct ir_burst equal_up = {9, {657, 1616, 332, 379, 147, 275, 486, 855, 461}};
    assert(ir_candidates(&equal_down, masks) && masks[0x55] == IR_CAPTURE_PAIR);
    assert(ir_candidates(&equal_up, masks) && masks[0xd5] == IR_CAPTURE_PAIR);
}

int main(void)
{
    check_first_row();
    check_q_and_p_captures();
    check_slot_18_width_limit();
    check_i_and_p_releases();
    check_right_bracket();
    check_k_release();
    uint8_t masks[256];
    /* Cardputer Zero mode2 capture after tapping A once. */
    struct ir_burst a = {9, {654, 477, 279, 338, 278, 546, 285, 1878, 496}};
    assert(ir_candidates(&a, masks) == 1 && masks[0x1c] == 7);

    /* Predicted S-down starts at relative slots 0,17,22,33,46 (103 us/bit). */
    struct ir_burst s = {9, {680, 1071, 275, 240, 275, 858, 275, 1064, 478}};
    assert(ir_candidates(&s, masks) == 2 && masks[0x13] == 2 && masks[0x1b] == 2);

    /* A-up loses the short run at slot 17 and collides with two other values. */
    struct ir_burst up = {7, {680, 453, 275, 1167, 275, 1888, 478}};
    assert(ir_candidates(&up, masks) == 3);
    assert(masks[0x5c] == 2 && masks[0x9c] == 2 && masks[0xdc] == 2);

    /* A-up with the run of two at relative slot 17 still visible. */
    struct ir_burst up_two = {9, {680, 453, 275, 343, 170, 654, 275, 1888, 478}};
    assert(ir_candidates(&up_two, masks) == 1 && masks[0x9c] == 5);

    /* Both halves of the minus tap from "ls -l" have a unique wire code. */
    struct ir_burst minus_down = {11, {652, 509, 105, 380, 332, 485, 286, 857, 696, 437, 491}};
    struct ir_burst minus_up = {13, {660, 470, 134, 378, 131, 692, 323, 196, 93, 524, 549, 589, 460}};
    assert(ir_candidates(&minus_down, masks) == 1 && masks[0x4e] == IR_JOINED_RUNS);
    assert(ir_candidates(&minus_up, masks) == 1 && masks[0xce] == IR_JOINED_RUNS);
    minus_up.us[6] += 6; /* Outside the three-slot window at the same bit rate. */
    minus_up.us[7] -= 6;
    assert(ir_candidates(&minus_up, masks) == 0);

    /* A T press needs two unjoined flashes at slot 25 and a joined run at
     * slot 38. Its release is already covered by the two-flash model. */
    struct ir_burst t = {11, {653, 476, 277, 425, 165, 574, 99, 1238, 357, 474, 465}};
    assert(ir_candidates(&t, masks) == 1 && masks[0x2c] == IR_MIXED_RUNS);
    assert(ir_models_compatible(masks[0x2c], IR_RUN_TWO));
    assert(!ir_models_compatible(masks[0x2c], IR_RUN_THREE));
    t.us[8] -= 97;
    t.us[9] += 97; /* Width between the joined and unjoined windows. */
    assert(ir_candidates(&t, masks) == 0);

    /* Mixed gaps fit both 0x4d and 0x4f here. The width at slot 33 is also
     * outside the recorded P template, so the fallback must stay silent. */
    struct ir_burst ambiguous = {11, {656, 986, 96, 528, 489, 657, 567, 145, 143, 472, 492}};
    assert(ir_candidates(&ambiguous, masks) == 0);
    for (unsigned int i = 0; i < sizeof(masks); ++i)
        assert(masks[i] == 0);

    /* Unlabelled captures. The matches below are model predictions, not
     * independent evidence of which physical keys were pressed. */
    struct ir_burst u1 = {9, {654, 985, 365, 260, 489, 655, 550, 784, 490}};
    struct ir_burst u2 = {9, {657, 987, 285, 346, 481, 651, 545, 796, 486}};
    struct ir_burst u3 = {9, {655, 1088, 286, 235, 591, 554, 278, 1054, 489}};
    struct ir_burst u4 = {9, {657, 1086, 98, 430, 584, 550, 279, 1063, 485}};
    assert(ir_candidates(&u1, masks) == 2 && masks[0x0d] == 4 && masks[0x0f] == 4);
    assert(ir_candidates(&u2, masks) == 2 && masks[0x8d] == 4 && masks[0x8f] == 4);
    assert(ir_candidates(&u3, masks) == 1 && masks[0x1b] == 4);
    assert(ir_candidates(&u4, masks) == 1 && masks[0x9b] == 4);
    /* A still shorter pulse fails the two-flash lower bound. */
    u4.us[2] -= 10;
    u4.us[3] += 10;
    assert(ir_candidates(&u4, masks) == 0);

    a.us[1] += 18;
    a.us[2] -= 18;
    assert(ir_candidates(&a, masks) == 1 && masks[0x1c] == 7);
    a.us[3] += 51; /* Move a mark halfway between adjacent bit slots. */
    a.us[5] -= 51;
    assert(ir_candidates(&a, masks) == 0);
    s.us[8] = 100;
    assert(ir_candidates(&s, masks) == 0);
    s.us[8] = 0;
    assert(ir_candidates(&s, masks) == 0);
    s.us[1] = UINT32_MAX;
    s.us[8] = 478;
    assert(ir_candidates(&s, masks) == 0);
    s.count = 0;
    assert(ir_candidates(&s, masks) == 0);
    s.count = 8;
    assert(ir_candidates(&s, masks) == 0);
    s.count = 129;
    assert(ir_candidates(&s, masks) == 0);
    for (unsigned int i = 0; i < sizeof(masks); ++i)
        assert(masks[i] == 0);

    puts("Palm infrared timing tests passed");
    return 0;
}
