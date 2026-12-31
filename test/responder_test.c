/* Answers one message, in hex on each line of stdin, as hex on stdout, or prints the registration if there is a
 * fourth argument. test/responder_test.py runs it.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>

#include "responder.h"

int main(int argc, char **argv) {
    static char line[8192];
    unsigned r[3], m[4], bad[4];
    if (argc < 4 || sscanf(argv[2], "%u.%u.%u", &r[0], &r[1], &r[2]) != 3) return 1;
    if (vs_parse(argv[3], m) < 0 || !vs_parse("", bad) || !vs_parse("1.2.3", bad) || !vs_parse("1.2.3.4x", bad)) return 1;
    const vs_firmware fw = { argv[1], { r[0], r[1], r[2] }, { m[0], m[1], m[2], m[3] } };
    if (argc > 4) {
        uint8_t out[VS_MESSAGE_MAX];
        const int size = vs_registration(&fw, 0x4321, out);
        printf("%d ", size);
        for (int i = 0; i < size; i++) printf("%02x", out[i]);
        printf("\n");
        return 0;
    }
    while (fgets(line, sizeof line, stdin)) {
        uint8_t in[4096], out[VS_MESSAGE_MAX];
        size_t n = 0;
        unsigned byte;
        vs_request rq;
        for (char *p = line; sscanf(p, "%2x", &byte) == 1; p += 2) in[n++] = (uint8_t)byte;
        int size = vs_answer(&fw, in, n, &rq, out);
        printf("%d ", size);
        for (int i = 0; i < size; i++) printf("%02x", out[i]);
        printf("\n");
    }
    return 0;
}
