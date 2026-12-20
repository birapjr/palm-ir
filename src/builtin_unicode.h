#ifndef BUILTIN_UNICODE_H
#define BUILTIN_UNICODE_H

#include <stddef.h>

/* Submit one UTF-8 character to the local APPLaunch text input service.
 * Returns zero on acknowledgment, or -1 with errno set. */
int palm_builtin_text(const unsigned char *utf8, size_t length);

#endif
