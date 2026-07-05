#ifndef PHPCPD_SIGNATURE_H
#define PHPCPD_SIGNATURE_H

/*
 * The signature layer — a native port of phpcpd's DefaultStrategy::tokenize().
 *
 * Turns PHP source into the exact `FileTokens` representation the clone
 * detector consumes: a 5-bytes-per-significant-token signature plus the two
 * per-token line tables. This is the shared input to every phpcpd engine.
 *
 * Faithful to LucianoPereira\PhpcpdNext\Detector\Strategy\DefaultStrategy:
 *   - only "array" tokens (PHP id >= 256) are considered; single-char tokens
 *     (';', '(', ...) are skipped entirely, as under `is_array($token)`;
 *   - 9 token types are ignored (whitespace/comments/tags/use/ns-separator);
 *   - each significant token contributes chr(id & 255) . pack('N', crc32(text));
 *   - optional Type-2 normalization (fuzzy / type-anchored) rewrites the text
 *     before the crc32.
 */

#include <stddef.h>
#include <stdint.h>

typedef enum {
    NORMALIZE_NONE = 0,       /* raw content (Type-1)                        */
    NORMALIZE_FUZZY,          /* --fuzzy: identifiers/literals -> placeholders */
    NORMALIZE_TYPE_ANCHORED,  /* --type-anchored: keep PHP type keywords     */
} normalize_mode;

typedef struct {
    int            number_of_lines;   /* count of '\n' in the source buffer */
    unsigned char *signature;         /* 5 * token_count bytes              */
    size_t         signature_len;
    int           *token_lines;       /* compressed line positions          */
    int           *token_real_lines;  /* real 1-based line numbers          */
    size_t         token_count;
} filetokens;

/* Build FileTokens from a source buffer. Returns NULL on OOM. */
filetokens *filetokens_build(const char *src, size_t len, normalize_mode mode);

void filetokens_free(filetokens *ft);

/* Standard CRC-32 (ISO-HDLC), identical to PHP's crc32(). Exposed for tests. */
uint32_t phpcpd_crc32(const unsigned char *data, size_t len);

/* Shared with the suffix-tree engine (same ignore list + normalization). */
int  phpcpd_is_ignored(int token_id);
void phpcpd_normalize(int token_code, const char *text, size_t len,
                      normalize_mode mode, const char **out, size_t *out_len);

#endif /* PHPCPD_SIGNATURE_H */
