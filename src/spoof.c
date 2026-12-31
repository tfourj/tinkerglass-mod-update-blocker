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
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "responder.h"
#include "spoof.h"

#define POLL_MS 500
#define CARD_FILE "/mnt/media_rw/sdcard0/update-blocker.cfg.sig"
#define CARD_CHECK_S 5

typedef struct {
    const char *reporting;
    unsigned release[3], module[4];
    const vs_file *config;     /* only of a version from the SD card */
} version;

/* The versions of each goggles model, as in DJI's configs: "Latest", so that apps offer no update,
 * "Older", so that they do, and "Stock", the installed one, for when read_stock cannot read it. The
 * choices in mod.json are the same on both models. */
enum { LATEST, STOCK, OLDER };
static const version N3[] = {
    [LATEST] = { "Reporting 01.00.1500 to apps", { 1, 0, 1500 }, { 10, 0, 69, 7 } },
    [STOCK] = { "Reporting 01.00.1500 to apps", { 1, 0, 1500 }, { 10, 0, 69, 7 } },
    [OLDER] = { "Reporting 01.00.0900 to apps", { 1, 0, 900 }, { 10, 0, 59, 41 } },
};
static const version G3[] = {
    [LATEST] = { "Reporting 01.00.1700 to apps", { 1, 0, 1700 }, { 10, 0, 69, 7 } },
    [STOCK] = { "Reporting 01.00.1600 to apps", { 1, 0, 1600 }, { 10, 0, 67, 17 } },
    [OLDER] = { "Reporting 01.00.1600 to apps", { 1, 0, 1600 }, { 10, 0, 67, 17 } },
};

static const tg_host *H;
static vs_firmware FW;
static vs_file CONFIG, INFO;
static _Atomic(const char *) g_detail;

static int setting(const char *key) {
    char v[8] = "";
    return H->cfg_get(NULL, key, v, sizeof v) > 0 && v[0] == '1';
}

static int is_n3(void) { return !strcmp(TG_PLATFORM, "zv300"); }

/* The installed version. DJI's updater writes the release to a property when it starts, such as
 * 01.00.15.00 for 01.00.1500, before the mod stops it; not on the Goggles 3.
 * Read only once it is stopped: during an update the property still has the old version. */
static const version *read_stock(void) {
    static char text[48];
    static version stock;
    if (stock.reporting) return &stock;
    char release[PROP_VALUE_MAX] = "", module[PROP_VALUE_MAX] = "";
    unsigned v[4];
    __system_property_get("dji.prop.external_version", release);
    __system_property_get("ro.dji.build.version", module);
    if (vs_parse(release, v) < 0 || vs_parse(module, stock.module) < 0) return &(is_n3() ? N3 : G3)[STOCK];
    stock.release[0] = v[0];
    stock.release[1] = v[1];
    stock.release[2] = v[2] * 100 + v[3];
    snprintf(text, sizeof text, "Reporting %02u.%02u.%04u to apps", v[0], v[1], stock.release[2]);
    stock.reporting = text;
    TG_LOG(H, TG_INFO, "read the stock version from the goggles: %s, module %s", release, module);
    return &stock;
}

/* Whether the file is there. It is empty if it is too big. */
static int read_file(const char *path, vs_file *f) {
    f->size = 0;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n;
    while (f->size < sizeof f->data && (n = read(fd, f->data + f->size, sizeof f->data - f->size)) > 0) {
        f->size += (size_t)n;
    }
    close(fd);
    if (f->size == sizeof f->data) f->size = 0;
    return 1;
}

/* Keeps the config in the mod's data folder, for when the card is not in the goggles. */
static void save_config(const char *folder, const char *path, const vs_file *f) {
    static vs_file saved;
    char part[272];
    if (read_file(path, &saved) && saved.size == f->size && !memcmp(saved.data, f->data, f->size)) return;
    mkdir(folder, 0755);
    snprintf(part, sizeof part, "%s.part", path);
    const int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    const int written = write(fd, f->data, f->size) == (ssize_t)f->size;
    if (close(fd) != 0 || !written || rename(part, path) != 0) unlink(part);
}

/* The version of the config on the SD card, else of the saved one, else the latest. A changed file gives
 * another address, as serve() and the status card compare only that. */
static const version *read_card(void) {
    static version versions[2];
    static vs_file files[2];
    static char texts[2][80];
    static int current;
    static time_t checked;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (versions[current].reporting && now.tv_sec - checked < CARD_CHECK_S) return &versions[current];
    checked = now.tv_sec;

    const int next = !current;
    version *v = &versions[next];
    vs_file *f = &files[next];
    char folder[200], saved[256] = "";
    if (H->path(TG_PATH_KIND_DATA, NULL, folder, sizeof folder) > 0) {
        snprintf(saved, sizeof saved, "%s/update-blocker.cfg.sig", folder);
    }
    const int on_card = read_file(CARD_FILE, f), found = on_card || read_file(saved, f);
    const int result = vs_read_config(f, TG_PLATFORM, v->release, v->module);
    const char *problem = "";
    if (result == VS_CONFIG_OK) {
        v->config = f;
        if (on_card && saved[0]) save_config(folder, saved, f);
    } else {
        *v = (is_n3() ? N3 : G3)[LATEST];
        f->size = 0;
        problem = !found ? "No config on the SD card. " :
                  result == VS_CONFIG_OTHER ? "SD card config is for other goggles. " :
                  "SD card config is not valid. ";
    }
    snprintf(texts[next], sizeof texts[next], "%sReporting %02u.%02u.%04u to apps", problem, v->release[0],
             v->release[1], v->release[2]);
    v->reporting = texts[next];
    if (versions[current].reporting && !strcmp(texts[0], texts[1]) && files[0].size == files[1].size &&
        !memcmp(files[0].data, files[1].data, f->size)) {
        return &versions[current];
    }
    current = next;
    return v;
}

static const version *chosen_version(void) {
    char v[16] = "";
    H->cfg_get(NULL, "version", v, sizeof v);
    if (!strcmp(v, "Stock")) return read_stock();
    if (!strcmp(v, "SD card")) return read_card();
    return &(is_n3() ? N3 : G3)[!strcmp(v, "Older") ? OLDER : LATEST];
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

static int send_to(int fd, unsigned address, const uint8_t *message, int size) {
    struct sockaddr_un a;
    socklen_t len = bus_name(&a, address);
    return sendto(fd, message, (size_t)size, 0, (struct sockaddr *)&a, len) == size;
}

/* Tells the apps every second that there is an updater. */
static void send_registration(int fd) {
    static time_t last;
    static unsigned sequence;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec == last) return;
    last = now.tv_sec;
    uint8_t out[VS_MESSAGE_MAX];
    send_to(fd, 0x1c01, out, vs_registration(&FW, VS_APP, ++sequence, out));
    send_to(fd, 0x1c01, out, vs_registration(&FW, VS_PC, ++sequence, out));
    if (FW.flags & VS_STAR) return;
    send_to(fd, 0x1c01, out, vs_device_registration(&FW, VS_APP, ++sequence, out));
    send_to(fd, 0x1c01, out, vs_device_registration(&FW, VS_PC, ++sequence, out));
}

static void log_registration(unsigned sender, int device, const uint8_t *in, ssize_t n) {
    static int before[2][2] = { { -1, -1 }, { -1, -1 } };
    const int result = n > VS_HEADER ? in[VS_HEADER] : 0xff;
    int *const last = &before[device][sender == VS_PC];
    if (result == *last) return;
    *last = result;
    TG_LOG(H, TG_INFO, "%s answered the %sregistration: 0x%02x", sender == VS_PC ? "Assistant" : "DJI Fly",
           device ? "device " : "", result);
}

static void answer(int fd) {
    uint8_t in[2048], out[VS_MESSAGE_MAX];
    vs_request rq;
    ssize_t n = recv(fd, in, sizeof in, 0);
    if (n <= 0) return;
    int size = vs_answer(&FW, in, (size_t)n, &rq, out);
    if (size < 0) TG_LOG(H, TG_WARN, "unknown message, %zd bytes", n);
    if (size == 0 && rq.set == 0 && (rq.id == VS_REGISTER || rq.id == VS_REGISTER_DEVICE)) {
        log_registration(rq.sender, rq.id == VS_REGISTER_DEVICE, in, n);
    }
    if (size <= 0) return;
    int sent = send_to(fd, rq.sender == 0x1e07 ? 0x1e07 : 0x1c01, out, size);
    const int refused = out[VS_HEADER] != 0;
    /* dji_blackbox asks for 21/05 every second */
    static unsigned refused_before;
    const unsigned key = rq.sender << 16 | (rq.set & 0xff) << 8 | (rq.id & 0xff);
    if (sent && refused && key == refused_before) return;
    if (sent && refused) refused_before = key;
    /* a file is read in many parts: only the first one is logged */
    if (sent && rq.id == 0x4f && n >= VS_HEADER + 5 && vs_get32(in + VS_HEADER + 1)) return;
    char type[8] = "";
    if (rq.id == 0x4f && n > VS_HEADER) snprintf(type, sizeof type, " (%u)", in[VS_HEADER]);
    TG_LOG(H, sent ? TG_INFO : TG_WARN, "%02x/%02x%s from %04x: %s%s", rq.set, rq.id, type, rq.sender,
           refused ? "refused" : "answered", sent ? "" : ", not sent");
}

/* DJI's config of the reported release from assets/, for Assistant, which checks its signature. */
static int read_shipped_config(void) {
    static vs_file shipped;
    char folder[200], path[256];
    if (H->path(TG_PATH_KIND_FILES, NULL, folder, sizeof folder) <= 0) return 0;
    snprintf(path, sizeof path, "%s/assets/" TG_PLATFORM "-%02u.%02u.%04u.cfg.sig", folder, FW.release[0],
             FW.release[1], FW.release[2]);
    read_file(path, &shipped);
    if (!vs_is_config_of(&FW, &shipped)) return 0;
    CONFIG = shipped;
    return 1;
}

static void set_version(const version *v) {
    memcpy(FW.release, v->release, sizeof FW.release);
    memcpy(FW.module, v->module, sizeof FW.module);
    read_file("/data/upgrade/" TG_PLATFORM "/" TG_PLATFORM ".cfg.sig", &CONFIG);
    read_file("/data/upgrade/device_info.json", &INFO);
    const int installed = vs_is_config_of(&FW, &CONFIG);
    vs_report(&FW, &CONFIG, &INFO);
    const char *source = installed ? "installed" : "edited";
    if (v->config) {
        CONFIG = *v->config;
        source = "SD card";
    } else if (!installed && read_shipped_config()) {
        source = "shipped";
    }
    TG_LOG(H, TG_INFO, "config: %s, %zu bytes, module list: %zu bytes", CONFIG.size ? source : "none", CONFIG.size,
           INFO.size);
}

static void *serve(void *arg) {
    (void)arg;
    int fd = -1;
    const version *reported = NULL;
    for (;;) {
        int wanted = setting("spoof") && setting("block") && updater_stopped();
        const version *v = wanted ? chosen_version() : NULL;
        if (fd >= 0 && !wanted) {
            close(fd);
            fd = -1;
        }
        const int taken = fd < 0 && wanted && (fd = take_address()) >= 0;
        if (fd >= 0 && (taken || v != reported)) {
            set_version(v);
            reported = v;
        }
        if (fd >= 0) send_registration(fd);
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
    static char product[8];
    H = host;
    FW.board = is_n3() ? TG_PLATFORM " gl Ver.02" : TG_PLATFORM " gl Ver.04";
    snprintf(product, sizeof product, "ZV%s", &TG_PLATFORM[2]);
    FW.product = product;
    FW.flags = is_n3() ? VS_STAR : 0;
    FW.config = &CONFIG;
    FW.info = &INFO;
    pthread_t thread;
    if (pthread_create(&thread, NULL, serve, NULL) != 0) {
        TG_LOG(H, TG_ERROR, "cannot start the responder");
        return;
    }
    pthread_detach(thread);
}
