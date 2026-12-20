#ifndef IR_REPLAY_H
#define IR_REPLAY_H

#include "lirc_capture.h"
#include <stdio.h>

/* Replay ir-ctl --mode2 text, reporting completed bursts in capture order. */
int ir_replay(FILE *input, void (*report)(const struct ir_burst *, void *), void *context);

#endif
