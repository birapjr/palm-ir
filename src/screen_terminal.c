#define _GNU_SOURCE
#include "screen_terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static bool valid_symbol(const unsigned char *s, size_t n)
{
    if (!s || n < 2 || n > 4)
        return false;
    unsigned char first = s[0];
    size_t width = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    if (first < 0xc2 || first > 0xf4 || n != width)
        return false;
    for (size_t i = 1; i < n; ++i)
        if ((s[i] & 0xc0) != 0x80)
            return false;
    return !(first == 0xe0 && s[1] < 0xa0) && !(first == 0xed && s[1] >= 0xa0) &&
           !(first == 0xf0 && s[1] < 0x90) && !(first == 0xf4 && s[1] >= 0x90);
}

static socklen_t address_for(uid_t uid, struct sockaddr_un *address)
{
    *address = (struct sockaddr_un){.sun_family = AF_UNIX};
    int n = snprintf(address->sun_path + 1, sizeof(address->sun_path) - 1,
                     "palm-ir-terminal.%lu", (unsigned long)uid);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
}

static int peer_uid(int fd, uid_t *uid)
{
    struct ucred peer;
    socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0)
        return -1;
    *uid = peer.uid;
    return 0;
}

static int readable(int fd, int timeout_ms)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int rc;
    do {
        rc = poll(&p, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0)
        errno = ETIMEDOUT;
    return rc > 0 ? 0 : -1;
}

int palm_terminal_symbol(const unsigned char *utf8, size_t length)
{
    if (!valid_symbol(utf8, length)) {
        errno = EINVAL;
        return -1;
    }
    uid_t uid = getuid();
    const char *sudo_uid = getenv("SUDO_UID");
    if (uid == 0 && sudo_uid) {
        char *end;
        errno = 0;
        unsigned long parsed = strtoul(sudo_uid, &end, 10);
        if (!*sudo_uid || strspn(sudo_uid, "0123456789") != strlen(sudo_uid) ||
            *end || errno || (uid_t)parsed != parsed || (uid_t)parsed == (uid_t)-1) {
            errno = EINVAL;
            return -1;
        }
        uid = (uid_t)parsed;
    }
    struct sockaddr_un address;
    socklen_t size = address_for(uid, &address);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    int rc = -1;
    uid_t peer;
    if (connect(fd, (struct sockaddr *)&address, size) < 0) {
        if (errno == ECONNREFUSED)
            rc = PALM_TERMINAL_ABSENT;
    } else if (peer_uid(fd, &peer) == 0) {
        if (peer != uid)
            errno = EACCES;
        else if (send(fd, utf8, length, MSG_NOSIGNAL) == (ssize_t)length && readable(fd, 400) == 0) {
            char ack;
            if (recv(fd, &ack, 1, MSG_TRUNC) == 1 && ack == 'K')
                rc = 0;
            else
                errno = EIO;
        }
    }
    int error = errno;
    close(fd);
    errno = error;
    return rc;
}

static int write_all(int fd, const unsigned char *data, size_t length)
{
    while (length) {
        ssize_t sent = write(fd, data, length);
        if (sent < 0 && errno == EINTR)
            continue;
        if (sent <= 0) {
            if (sent == 0)
                errno = EIO;
            return -1;
        }
        data += sent;
        length -= (size_t)sent;
    }
    return 0;
}

static int receive_symbol(int listener, int master)
{
    int client = accept4(listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (client < 0)
        return errno == EAGAIN || errno == EINTR || errno == ECONNABORTED ? 0 : -1;
    uid_t peer;
    int rc = 0;
    if (peer_uid(client, &peer) == 0 && (peer == getuid() || peer == 0) &&
        readable(client, 100) == 0) {
        unsigned char symbol[4];
        ssize_t size = recv(client, symbol, sizeof(symbol), MSG_TRUNC);
        if (size > 0 && valid_symbol(symbol, (size_t)size)) {
            rc = write_all(master, symbol, (size_t)size);
            if (rc == 0)
                (void)send(client, "K", 1, MSG_NOSIGNAL);
        }
    }
    int error = errno;
    close(client);
    errno = error;
    return rc;
}

static int relay(int master, int listener, int signals, pid_t shell, int *status, bool *exited)
{
    struct pollfd io[] = {
        {master, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0},
        {listener, POLLIN, 0}, {signals, POLLIN, 0}
    };
    unsigned char bytes[2048];
    for (;;) {
        int n = poll(io, 4, *exited ? 0 : -1);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return -1;
        if (io[0].revents) {
            ssize_t len = read(master, bytes, sizeof(bytes));
            if (len < 0 && errno != EIO && errno != EINTR)
                return -1;
            if (len == 0 || (len < 0 && errno == EIO))
                return 0;
            if (len > 0 && write_all(STDOUT_FILENO, bytes, (size_t)len) < 0)
                return -1;
        } else if (*exited) {
            return 0;
        }
        if (io[3].revents) {
            struct signalfd_siginfo signal;
            if (read(signals, &signal, sizeof(signal)) != sizeof(signal))
                return -1;
            if (signal.ssi_signo == SIGWINCH) {
                struct winsize size;
                if (ioctl(STDIN_FILENO, TIOCGWINSZ, &size) == 0)
                    (void)ioctl(master, TIOCSWINSZ, &size);
            } else if (signal.ssi_signo == SIGCHLD) {
                *exited = waitpid(shell, status, WNOHANG) == shell;
            } else {
                errno = EINTR;
                return -1;
            }
        }
        if (io[1].revents && !*exited) {
            ssize_t len = read(STDIN_FILENO, bytes, sizeof(bytes));
            if (len < 0 && errno == EINTR)
                continue;
            if (len <= 0) {
                if (len == 0)
                    errno = EPIPE;
                return -1;
            }
            if (write_all(master, bytes, (size_t)len) < 0)
                return -1;
        }
        if (io[2].revents && !*exited && receive_symbol(listener, master) < 0)
            return -1;
    }
}

int palm_terminal_run(void)
{
    if (getuid() != geteuid() || (geteuid() == 0 && getenv("SUDO_UID") &&
                                  strcmp(getenv("SUDO_UID"), "0") != 0)) {
        fputs("Run --terminal as your normal user, without sudo.\n", stderr);
        return EXIT_FAILURE;
    }
    struct termios saved;
    struct winsize size;
    if (tcgetattr(STDIN_FILENO, &saved) < 0 || !isatty(STDOUT_FILENO) ||
        ioctl(STDIN_FILENO, TIOCGWINSZ, &size) < 0 || tcgetpgrp(STDIN_FILENO) != getpgrp()) {
        fputs("--terminal requires a foreground interactive terminal.\n", stderr);
        return EXIT_FAILURE;
    }
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    int signals = -1, master = -1, status = 0, rc = EXIT_FAILURE;
    bool masked = false, raw = false, exited = false;
    sigset_t mask, previous;
    pid_t shell = -1;
    struct sockaddr_un address;
    socklen_t addrlen = address_for(getuid(), &address);
    if (listener < 0 || bind(listener, (struct sockaddr *)&address, addrlen) < 0 || listen(listener, 8) < 0)
        goto failed;
    sigemptyset(&mask);
    const int watched[] = {SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGWINCH, SIGCHLD};
    for (size_t i = 0; i < sizeof(watched)/sizeof(watched[0]); ++i)
        sigaddset(&mask, watched[i]);
    if (sigprocmask(SIG_BLOCK, &mask, &previous) < 0)
        goto failed;
    masked = true;
    signals = signalfd(-1, &mask, SFD_CLOEXEC);
    if (signals < 0)
        goto failed;
    struct termios mode = saved;
    cfmakeraw(&mode);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) < 0)
        goto failed;
    raw = true;
    shell = forkpty(&master, NULL, &saved, &size);
    if (shell < 0)
        goto failed;
    if (shell == 0) {
        close(listener);
        close(signals);
        sigprocmask(SIG_SETMASK, &previous, NULL);
        const char *program = getenv("SHELL");
        if (!program || *program != '/')
            program = "/bin/sh";
        execl(program, program, "-i", (char *)NULL);
        perror(program);
        _exit(127);
    }
    if (relay(master, listener, signals, shell, &status, &exited) < 0)
        goto failed;
    if (!exited && waitpid(shell, &status, 0) < 0)
        goto failed;
    exited = true;
    rc = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    goto done;

failed:
    perror("Palm screen terminal");
done:
    if (raw && tcsetattr(STDIN_FILENO, TCSANOW, &saved) < 0)
        perror("Restoring terminal");
    if (master >= 0)
        close(master);
    if (shell > 0 && !exited)
        (void)kill(shell, SIGHUP);
    if (signals >= 0)
        close(signals);
    if (listener >= 0)
        close(listener);
    if (masked)
        sigprocmask(SIG_SETMASK, &previous, NULL);
    return rc;
}
