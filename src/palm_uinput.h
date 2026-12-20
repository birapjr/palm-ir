#ifndef PALM_UINPUT_H
#define PALM_UINPUT_H

/* Return a virtual keyboard descriptor, or -1 with errno set. */
int palm_uinput_open(void);

/* Send one Linux EV_KEY (0 = release, 1 = press, 2 = repeat) and SYN_REPORT. */
int palm_uinput_key(int fd, unsigned int code, int value);

void palm_uinput_close(int fd);

#endif
