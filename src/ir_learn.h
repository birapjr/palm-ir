#ifndef IR_LEARN_H
#define IR_LEARN_H

/* Prompt on stderr and read controls from stdin. NULL only_key walks the
 * whole keyboard. Returns EXIT_SUCCESS or EXIT_FAILURE. */
int ir_learn(int fd, const char *profile_path, const char *only_key);

#endif
