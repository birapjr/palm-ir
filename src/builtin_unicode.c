#define _POSIX_C_SOURCE 200809L
#include "builtin_unicode.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>

/* Stable libzmq.so.5 C ABI. Text input is optional on older firmware.
 * Resolve these functions at runtime so ordinary evdev input remains usable
 * when APPLaunch has been built without ZeroMQ. */
enum {
    ZMQ_REQ = 3, ZMQ_LINGER = 17, ZMQ_RCVTIMEO = 27,
    ZMQ_SNDTIMEO = 28, ZMQ_IMMEDIATE = 39
};

struct zmq_api {
    void *(*ctx_new)(void);
    int (*ctx_term)(void *);
    void *(*socket)(void *, int);
    int (*close)(void *);
    int (*setsockopt)(void *, int, const void *, size_t);
    int (*connect)(void *, const char *);
    int (*send)(void *, const void *, size_t, int);
    int (*recv)(void *, void *, size_t, int);
};

static bool load_function(void *library, const char *name, void *dest)
{
    /* POSIX dlsym also returns function addresses as void pointers. */
    _Static_assert(sizeof(void *) == sizeof(void (*)(void)), "Linux pointer size");
    void *address = dlsym(library, name);
    if (!address)
        return false;
    memcpy(dest, &address, sizeof(address));
    return true;
}

static bool load_api(void *library, struct zmq_api *api)
{
#define LOAD(name) load_function(library, "zmq_" #name, &api->name)
    return LOAD(ctx_new) && LOAD(ctx_term) && LOAD(socket) && LOAD(close)
        && LOAD(setsockopt) && LOAD(connect) && LOAD(send) && LOAD(recv);
#undef LOAD
}

static int send_character(const struct zmq_api *api, void *socket,
                          const unsigned char *utf8, size_t length)
{
    const int zero = 0, one = 1, timeout_ms = 150;
    if (api->setsockopt(socket, ZMQ_LINGER, &zero, sizeof(zero)) < 0 ||
        api->setsockopt(socket, ZMQ_IMMEDIATE, &one, sizeof(one)) < 0 ||
        api->setsockopt(socket, ZMQ_SNDTIMEO, &timeout_ms, sizeof(timeout_ms)) < 0 ||
        api->setsockopt(socket, ZMQ_RCVTIMEO, &timeout_ms, sizeof(timeout_ms)) < 0 ||
        api->connect(socket, "tcp://127.0.0.1:5557") < 0)
        return -1;

    char request[5 + 4] = "text ";
    memcpy(request + 5, utf8, length);
    if (api->send(socket, request, 5 + length, 0) < 0)
        return -1;
    char reply[sizeof("OK text") - 1];
    int received = api->recv(socket, reply, sizeof(reply), 0);
    if (received < 0)
        return -1;
    if (received != (int)sizeof(reply) || memcmp(reply, "OK text", sizeof(reply))) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

int palm_builtin_text(const unsigned char *utf8, size_t length)
{
    if (!utf8 || length == 0 || length > 4 || memchr(utf8, 0, length)) {
        errno = EINVAL;
        return -1;
    }
    void *library = dlopen("libzmq.so.5", RTLD_NOW | RTLD_LOCAL);
    struct zmq_api api;
    if (!library || !load_api(library, &api)) {
        if (library)
            dlclose(library);
        errno = ENOTSUP;
        return -1;
    }

    void *context = api.ctx_new();
    void *socket = context ? api.socket(context, ZMQ_REQ) : NULL;
    int rc = socket ? send_character(&api, socket, utf8, length) : -1;
    int saved = errno;
    if (socket)
        api.close(socket);
    if (context)
        while (api.ctx_term(context) < 0 && errno == EINTR)
            continue;
    dlclose(library);
    if (rc < 0)
        errno = saved == EAGAIN ? ETIMEDOUT : saved;
    return rc;
}
