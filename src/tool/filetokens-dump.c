/*
 * filetokens-dump — dumps the native FileTokens as newline-delimited JSON,
 * one object per significant token (index, id low byte, crc32, compressed &
 * real line), byte-compatible with bin/dump-filetokens.php (which drives the
 * real phpcpd DefaultStrategy::tokenize()). Diffing the two verifies the
 * signature layer against shipped phpcpd code.
 *
 * Usage: filetokens-dump [--fuzzy|--type-anchored] <file.php>
 */
#include "signature.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    normalize_mode mode = NORMALIZE_NONE;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--fuzzy") == 0) {
            mode = NORMALIZE_FUZZY;
        } else if (strcmp(argv[i], "--type-anchored") == 0) {
            mode = NORMALIZE_TYPE_ANCHORED;
        } else {
            path = argv[i];
        }
    }
    if (!path) {
        fprintf(stderr, "usage: %s [--fuzzy|--type-anchored] <file.php>\n", argv[0]);
        return 1;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize < 0) { fclose(f); return 1; }
    char *buf = (char *)malloc((size_t)fsize + 1);
    if (!buf) { fclose(f); return 1; }
    size_t got = fread(buf, 1, (size_t)fsize, f);
    fclose(f);

    filetokens *ft = filetokens_build(buf, got, mode);
    free(buf);
    if (!ft) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    /* Header line: file-level totals. */
    printf("{\"lines\":%d,\"tokens\":%zu}\n", ft->number_of_lines, ft->token_count);

    for (size_t i = 0; i < ft->token_count; i++) {
        const unsigned char *rec = ft->signature + i * 5;
        unsigned int tb  = rec[0];
        uint32_t     crc = ((uint32_t)rec[1] << 24) | ((uint32_t)rec[2] << 16)
                         | ((uint32_t)rec[3] << 8)  | (uint32_t)rec[4];
        printf("{\"i\":%zu,\"tb\":%u,\"crc\":%u,\"cl\":%d,\"rl\":%d}\n",
               i, tb, crc, ft->token_lines[i], ft->token_real_lines[i]);
    }

    filetokens_free(ft);
    return 0;
}
