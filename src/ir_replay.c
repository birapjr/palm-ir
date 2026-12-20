#define _POSIX_C_SOURCE 200809L
#include "ir_replay.h"

#include <errno.h>
#include <linux/lirc.h>
#include <stdlib.h>
#include <string.h>

static int parse_word(char *line, uint32_t *word)
{
    const char *spaces = " \t\r\n";
    char *rest;
    char *kind = strtok_r(line, spaces, &rest);
    if (!kind || kind[0] == '#')
        return 0;
    char *number = strtok_r(NULL, spaces, &rest);
    if (strtok_r(NULL, spaces, &rest))
        return -1;

    uint32_t type;
    if (strcmp(kind, "pulse") == 0)
        type = LIRC_MODE2_PULSE;
    else if (strcmp(kind, "space") == 0)
        type = LIRC_MODE2_SPACE;
    else if (strcmp(kind, "timeout") == 0)
        type = LIRC_MODE2_TIMEOUT;
    else if (strcmp(kind, "carrier") == 0 || strcmp(kind, "frequency") == 0)
        type = LIRC_MODE2_FREQUENCY;
    else if (strcmp(kind, "overflow") == 0)
        type = LIRC_MODE2_OVERFLOW;
    else
        return -1;

    unsigned long value = 0;
    if (number) {
        char *end;
        if (*number < '0' || *number > '9')
            return -1;
        value = strtoul(number, &end, 10);
        if (*end || value > LIRC_VALUE_MASK)
            return -1;
    } else if (type != LIRC_MODE2_OVERFLOW) {
        return -1;
    }
    *word = type | (uint32_t)value;
    return 1;
}

int ir_replay(FILE *input, void (*report)(const struct ir_burst *, void *), void *context)
{
    struct ir_capture state = {0};
    struct ir_burst burst;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, input)) >= 0) {
        uint32_t word;
        int parsed = memchr(line, '\0', (size_t)length) ? -1 : parse_word(line, &word);
        if (parsed < 0) {
            free(line);
            errno = EINVAL;
            return -1;
        }
        if (parsed && ir_feed_word(&state, word, &burst))
            report(&burst, context);
    }
    free(line);
    if (ferror(input) || !feof(input))
        return -1;
    /* A one-shot capture ends immediately after its last pulse. */
    if (ir_feed_word(&state, LIRC_MODE2_TIMEOUT, &burst))
        report(&burst, context);
    return 0;
}
