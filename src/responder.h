/*
 * responder.h: the updater's answers to version requests. No I/O, so test/responder_test.c can run it.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef VERSION_SPOOF_RESPONDER_H
#define VERSION_SPOOF_RESPONDER_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A message between DJI's services on the goggles (duml_mb_logic in libduml_frwk.so), little endian:
 *   0 magic, 4 target machine, 6 target, 8 source, 10 source machine, 12 sequence, 14 attributes,
 *   16 command set << 16 | command, 20 payload length, 22 more attributes, 24 payload */
#define VS_MAGIC 0xdead1221u
#define VS_HEADER 24
#define VS_RELEASE_SIZE 129
#define VS_CHUNK 256
#define VS_MESSAGE_MAX (VS_HEADER + 9 + VS_CHUNK)
#define VS_CONFIG_HEADER 0xe0
#define VS_CONFIG_MAX 512
#define VS_UPDATER 0x1c05
#define VS_APP 0x0200
#define VS_REGISTER 0x82
#define VS_REGISTRATION_SIZE 64
#define VS_NO_HANDLER 0xe0

typedef struct {
    const char *board;         /* such as zv300 gl Ver.02, at most 16 characters, the first 5 the product */
    unsigned release[3];       /* such as 01.00.0900 */
    unsigned module[4];        /* the goggles' own module, such as 10.00.59.41 */
} vs_firmware;

typedef struct {
    unsigned set, id, sender;
} vs_request;

static inline void vs_put16(uint8_t *p, unsigned v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline unsigned vs_get16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

static inline void vs_put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i);
}

static inline uint32_t vs_get32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Reads a version such as 10.00.69.07. 0 ok. */
static inline int vs_parse(const char *text, unsigned v[4]) {
    char end;
    return sscanf(text, "%2u.%2u.%2u.%2u%c", &v[0], &v[1], &v[2], &v[3], &end) == 4 ? 0 : -1;
}

/* The config of the reported release: DJI's container with one part and no signature, which DJI Fly
 * does not check, then the few fields that it needs. Returns its size. */
static inline size_t vs_config(const vs_firmware *fw, uint8_t out[VS_CONFIG_MAX]) {
    char release[16];
    snprintf(release, sizeof release, "%02u.%02u.%04u", fw->release[0] % 100, fw->release[1] % 100,
             fw->release[2] % 10000);
    memset(out, 0, VS_CONFIG_MAX);
    const int xml = snprintf((char *)out + VS_CONFIG_HEADER, VS_CONFIG_MAX - VS_CONFIG_HEADER,
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<dji><device id=\"%.5s\"><firmware formal=\"%s\">"
        "<release version=\"%s\" antirollback=\"0\" enforce=\"0\"></release>"
        "</firmware></device></dji>\n", fw->board, release, release);
    memcpy(out, "IM*H", 4);
    vs_put32(out + 4, 2);
    vs_put32(out + 8, (uint32_t)(VS_CONFIG_HEADER + xml));
    vs_put32(out + 0x10, VS_CONFIG_HEADER);
    vs_put32(out + 0x18, (uint32_t)xml);
    vs_put32(out + 0x1c, (uint32_t)(VS_CONFIG_HEADER + xml));
    vs_put32(out + 0x9c, 1);
    vs_put32(out + 0xc8, (uint32_t)xml);
    return (size_t)(VS_CONFIG_HEADER + xml);
}

/* The part of the config that a request asks for: its size at 1, what is left after it at 5, the data at 9. */
static inline size_t vs_config_chunk(const vs_firmware *fw, uint32_t offset, uint32_t length, uint8_t *out) {
    uint8_t config[VS_CONFIG_MAX];
    const size_t size = vs_config(fw, config);
    size_t left = offset < size ? size - offset : 0;
    size_t n = length < VS_CHUNK ? length : VS_CHUNK;
    if (n > left) n = left;
    out[0] = 0;
    vs_put32(out + 1, (uint32_t)n);
    vs_put32(out + 5, (uint32_t)(left - n));
    if (n) memcpy(out + 9, config + offset, n);
    return 9 + n;
}

static inline size_t vs_payload(const vs_firmware *fw, const vs_request *rq, const uint8_t *in, size_t n, uint8_t *out) {
    if (rq->set == 0 && rq->id == 0x01) {
        const uint32_t v = fw->module[0] << 24 | fw->module[1] << 16 | fw->module[2] << 8 | fw->module[3];
        memset(out, 0, 31);
        out[1] = 0x12;
        memcpy(out + 2, fw->board, strnlen(fw->board, 16));
        vs_put32(out + 18, v);
        vs_put32(out + 22, v);
        vs_put32(out + 26, 0xc0000001);
        return 31;
    }
    if (rq->set == 0 && rq->id == 0x4f && n >= 9 && in[0] == 4) {
        memset(out, 0, VS_RELEASE_SIZE);
        vs_put32(out + 1, 4);
        out[9] = (uint8_t)(fw->release[2] % 100);
        out[10] = (uint8_t)(fw->release[2] / 100);
        out[11] = (uint8_t)fw->release[1];
        out[12] = (uint8_t)fw->release[0];
        return VS_RELEASE_SIZE;
    }
    if (rq->set == 0 && rq->id == 0x4f && n >= 9 && in[0] == 1) {
        return vs_config_chunk(fw, vs_get32(in + 1), vs_get32(in + 5), out);
    }
    out[0] = VS_NO_HANDLER;
    return 1;
}

/* What the updater sends to the app every second. DJI Fly checks for updates only after it: the
 * product at 0, the updater's address at 32. Returns its size. */
static inline int vs_registration(const vs_firmware *fw, unsigned sequence, uint8_t out[VS_MESSAGE_MAX]) {
    memset(out, 0, VS_HEADER + VS_REGISTRATION_SIZE);
    vs_put32(out, VS_MAGIC);
    vs_put16(out + 6, VS_APP);
    vs_put16(out + 8, VS_UPDATER);
    vs_put16(out + 12, sequence);
    vs_put16(out + 14, 0x40);
    vs_put32(out + 16, VS_REGISTER);
    vs_put16(out + 20, VS_REGISTRATION_SIZE);
    memcpy(out + VS_HEADER, fw->board, strnlen(fw->board, 5));
    vs_put32(out + VS_HEADER + 32, VS_UPDATER);
    return VS_HEADER + VS_REGISTRATION_SIZE;
}

/* The answer to one message, 0 if it gets none, -1 if it is not a valid one. */
static inline int vs_answer(const vs_firmware *fw, const uint8_t *in, size_t n, vs_request *rq,
                            uint8_t out[VS_MESSAGE_MAX]) {
    if (n < VS_HEADER || vs_get32(in) != VS_MAGIC) return -1;
    const size_t length = vs_get16(in + 20);
    if (n != VS_HEADER + length) return -1;
    const unsigned attributes = vs_get16(in + 14);
    const uint32_t command = vs_get32(in + 16);
    *rq = (vs_request){ command >> 16, command & 0xffff, vs_get16(in + 8) };
    if (vs_get16(in + 6) != VS_UPDATER || attributes & 0x80 || !(attributes & 0x60)) return 0;
    const size_t size = vs_payload(fw, rq, in + VS_HEADER, length, out + VS_HEADER);
    memcpy(out, in, VS_HEADER);
    vs_put16(out + 4, vs_get16(in + 10));
    vs_put16(out + 6, rq->sender);
    vs_put16(out + 8, VS_UPDATER);
    vs_put16(out + 10, vs_get16(in + 4));
    vs_put16(out + 14, (attributes & 0xf6f) | 0x80);
    vs_put16(out + 20, (unsigned)size);
    return (int)(VS_HEADER + size);
}

#endif
