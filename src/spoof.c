/*
 * spoof: answers for DJI's update service while the mod keeps it stopped.
 *
 * DJI's services talk over datagram sockets named after their address. The updater's is
 * 0x1c05; its answers to everyone but the test tool go through dji_sys (0x1c01), as in its routes in
 * /system/etc/dji.json. update_block.c starts the updater again only once this socket is closed.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include <unistd.h>

#include "responder.h"
#include "spoof.h"

#define POLL_MS 500

typedef struct {
    const char *reporting;
    unsigned release, module[4];
} version;

/* The versions of each goggles model, as in DJI's configs: "Latest", so that apps offer no update,
 * "Older", so that they do, and "Stock", the installed one, which is the only one that "platforms" in
 * mod.json allows. The choices in mod.json are the same on both models. */
enum { LATEST, STOCK, OLDER };
static const version N3[] = {
    [LATEST] = { "Reporting 01.00.1500 to apps", 1500, { 10, 0, 69, 7 } },
    [STOCK] = { "Reporting 01.00.1500 to apps", 1500, { 10, 0, 69, 7 } },
    [OLDER] = { "Reporting 01.00.0900 to apps", 900, { 10, 0, 59, 41 } },
};
static const version G3[] = {
    [LATEST] = { "Reporting 01.00.1700 to apps", 1700, { 10, 0, 69, 7 } },
    [STOCK] = { "Reporting 01.00.1600 to apps", 1600, { 10, 0, 67, 17 } },
    [OLDER] = { "Reporting 01.00.1600 to apps", 1600, { 10, 0, 67, 17 } },
};

static const tg_host *H;
static vs_firmware FW;
static _Atomic(const char *) g_detail;

static int setting(const char *key) {
    char v[8] = "";
    return H->cfg_get(NULL, key, v, sizeof v) > 0 && v[0] == '1';
}

static int is_n3(void) { return !strcmp(TG_PLATFORM, "zv300"); }

static const version *chosen_version(void) {
    char v[16] = "";
    H->cfg_get(NULL, "version", v, sizeof v);
    return &(is_n3() ? N3 : G3)[!strcmp(v, "Stock") ? STOCK : !strcmp(v, "Older") ? OLDER : LATEST];
}

static int updater_stopped(void) {
    char service[PROP_VALUE_MAX] = "", enabled[PROP_VALUE_MAX] = "";
    __system_property_get("init.svc.dji_upgrade", service);
    __system_property_get("dji.upgrade_service", enabled);
    return !strcmp(service, "stopped") && !strcmp(enabled, "0");
}

static socklen_t bus_name(struct sockaddr_un *a, unsigned address) {
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    int n = snprintf(a->sun_path + 1, sizeof a->sun_path - 1, "/duss/mb/0x%x", address);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n);
}

static int take_address(void) {
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    if (bind(fd, (struct sockaddr *)&a, bus_name(&a, 0x1c05)) == 0) return fd;
    int e = errno;
    close(fd);
    errno = e;
    return -1;
}

static void answer(int fd) {
    uint8_t in[2048], out[VS_MESSAGE_MAX];
    vs_request rq;
    ssize_t n = recv(fd, in, sizeof in, 0);
    if (n <= 0) return;
    int size = vs_answer(&FW, in, (size_t)n, &rq, out);
    if (size < 0) TG_LOG(H, TG_WARN, "unknown message, %zd bytes", n);
    if (size <= 0) return;
    struct sockaddr_un a;
    socklen_t len = bus_name(&a, rq.sender == 0x1e07 ? 0x1e07 : 0x1c01);
    int sent = sendto(fd, out, (size_t)size, 0, (struct sockaddr *)&a, len) == size;
    TG_LOG(H, sent ? TG_INFO : TG_WARN, "%02x/%02x from %04x: %s%s", rq.set, rq.id, rq.sender,
           out[VS_HEADER] ? "refused" : "answered", sent ? "" : ", not sent");
}

static void set_version(const version *v) {
    FW.release[0] = 1;
    FW.release[1] = 0;
    FW.release[2] = v->release;
    memcpy(FW.module, v->module, sizeof FW.module);
}

static void *serve(void *arg) {
    (void)arg;
    int fd = -1;
    for (;;) {
        int wanted = setting("spoof") && setting("block") && updater_stopped();
        const version *v = chosen_version();
        set_version(v);
        if (fd >= 0 && !wanted) {
            close(fd);
            fd = -1;
        }
        if (fd < 0 && wanted) fd = take_address();
        const char *detail = fd >= 0 ? v->reporting : NULL;
        if (detail != atomic_exchange(&g_detail, detail)) {
            TG_LOG(H, TG_INFO, "%s", detail ? detail : "No longer reporting another version");
        }
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, fd < 0 ? 1000 : POLL_MS) > 0) answer(fd);
    }
    return NULL;
}

const char *spoof_detail(void) { return atomic_load(&g_detail); }

void spoof_init(const tg_host *host) {
    H = host;
    FW.board = is_n3() ? TG_PLATFORM " gl Ver.02" : TG_PLATFORM " gl Ver.04";
    pthread_t thread;
    if (pthread_create(&thread, NULL, serve, NULL) != 0) {
        TG_LOG(H, TG_ERROR, "cannot start the responder");
        return;
    }
    pthread_detach(thread);
}
