#ifndef IR_PROFILE_H
#define IR_PROFILE_H

#include "lirc_capture.h"

enum { IR_PROFILE_MAX_EXAMPLES = 4 };

struct ir_profile;

/* The profile is heap allocated. Release it with free(). */
struct ir_profile *ir_profile_new(void);
unsigned int ir_profile_count(const struct ir_profile *profile, uint8_t raw);
void ir_profile_clear(struct ir_profile *profile, uint8_t raw);
bool ir_profile_valid(const struct ir_burst *burst);
bool ir_profile_similar(const struct ir_burst *a, const struct ir_burst *b);

/* All 256 raw Palm bytes are valid labels, including the release bit.
 * add/load/save return 0 on success or -1 with errno on failure. */
int ir_profile_add(struct ir_profile *profile, uint8_t raw, const struct ir_burst *burst);
int ir_profile_load(struct ir_profile *profile, const char *path);
int ir_profile_save(const struct ir_profile *profile, const char *path);

/* Set hits[raw] to 1 for every matching label, 0 otherwise. */
unsigned int ir_profile_match(const struct ir_profile *profile, const struct ir_burst *burst,
                              uint8_t hits[256]);

#endif
