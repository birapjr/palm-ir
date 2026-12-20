#ifndef SCREEN_TERMINAL_H
#define SCREEN_TERMINAL_H

#include <stddef.h>

/* Run a PTY-backed interactive shell on the current terminal. */
int palm_terminal_run(void);

enum { PALM_TERMINAL_ABSENT = 1 };

/* Zero means the shell wrote the UTF-8 symbol to its PTY. PALM_TERMINAL_ABSENT
 * means connect found no listener and no bytes were sent. Other failures
 * return -1 with errno set, including when acknowledgment is lost. */
int palm_terminal_symbol(const unsigned char *utf8, size_t length);

#endif
