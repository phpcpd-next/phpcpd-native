#include "signature.h"

#include "phptok.h"          /* public libphptok API              */
#include "phptok_tokens.h"   /* T_* id constants (real PHP values) */

#include <stdlib.h>
#include <string.h>

/* --- standard CRC-32 / ISO-HDLC, matches PHP crc32() ------------------- */
uint32_t phpcpd_crc32(const unsigned char *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* --- the 9 ignored token types (AbstractStrategy::$tokensIgnoreList) ---- */
int phpcpd_is_ignored(int id) {
    switch (id) {
        case T_INLINE_HTML:
        case T_COMMENT:
        case T_DOC_COMMENT:
        case T_OPEN_TAG:
        case T_OPEN_TAG_WITH_ECHO:
        case T_CLOSE_TAG:
        case T_WHITESPACE:
        case T_USE:
        case T_NS_SEPARATOR:
            return 1;
        default:
            return 0;
    }
}

/* --- TokenNormalizer::$phpTypes (type-anchored mode) ------------------- */
static int is_php_type(const char *s, size_t len) {
    static const char *const types[] = {
        "int", "string", "bool", "float", "array", "null", "void", "never",
        "mixed", "object", "callable", "iterable", "self", "static", "parent",
        "false", "true",
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        if (strlen(types[i]) == len && memcmp(types[i], s, len) == 0) {
            return 1;
        }
    }
    return 0;
}

/*
 * TokenNormalizer::normalize(). Returns the text to hash via (*out, *out_len);
 * for the pass-through cases that is the original token text.
 */
void phpcpd_normalize(int id, const char *text, size_t len, normalize_mode mode,
                      const char **out, size_t *out_len) {
    if (mode == NORMALIZE_NONE) {
        *out = text;
        *out_len = len;
        return;
    }
    switch (id) {
        case T_VARIABLE:
            *out = "$"; *out_len = 1; return;
        case T_STRING:
            if (mode == NORMALIZE_TYPE_ANCHORED && is_php_type(text, len)) {
                *out = text; *out_len = len;
            } else {
                *out = "ID"; *out_len = 2;
            }
            return;
        case T_LNUMBER:
        case T_DNUMBER:
            *out = "NUM"; *out_len = 3; return;
        case T_CONSTANT_ENCAPSED_STRING:
            *out = "STR"; *out_len = 3; return;
        default:
            *out = text; *out_len = len; return;
    }
}

filetokens *filetokens_build(const char *src, size_t len, normalize_mode mode) {
    filetokens *ft = (filetokens *)calloc(1, sizeof *ft);
    if (!ft) {
        return NULL;
    }

    /* numberOfLines = substr_count($buffer, "\n") */
    int nlines = 0;
    for (size_t i = 0; i < len; i++) {
        if (src[i] == '\n') {
            nlines++;
        }
    }
    ft->number_of_lines = nlines;

    phptok_tokenizer *t = phptok_new(src, len);
    if (!t) {
        free(ft);
        return NULL;
    }

    /* Grow-on-demand buffers; capacity in tokens. */
    size_t cap = 256;
    ft->signature = (unsigned char *)malloc(cap * 5);
    ft->token_lines = (int *)malloc(cap * sizeof(int));
    ft->token_real_lines = (int *)malloc(cap * sizeof(int));
    if (!ft->signature || !ft->token_lines || !ft->token_real_lines) {
        phptok_free(t);
        filetokens_free(ft);
        return NULL;
    }

    int last_token_line = 0;
    size_t n = 0;   /* significant token count (tokenNr) */

    phptok_token tok;
    while (phptok_next(t, &tok)) {
        /* Mirror `if (is_array($token))`: only PHP "array" tokens, id >= 256.
         * Single-char tokens are skipped without touching last_token_line. */
        if (tok.id < 256) {
            continue;
        }

        if (!phpcpd_is_ignored(tok.id)) {
            if (n == cap) {
                cap *= 2;
                ft->signature = (unsigned char *)realloc(ft->signature, cap * 5);
                ft->token_lines = (int *)realloc(ft->token_lines, cap * sizeof(int));
                ft->token_real_lines = (int *)realloc(ft->token_real_lines, cap * sizeof(int));
                if (!ft->signature || !ft->token_lines || !ft->token_real_lines) {
                    phptok_free(t);
                    filetokens_free(ft);
                    return NULL;
                }
            }

            int delta = tok.line - last_token_line;
            ft->token_lines[n] = (n == 0) ? delta : ft->token_lines[n - 1] + delta;
            ft->token_real_lines[n] = tok.line;

            const char *ntext;
            size_t nlen;
            phpcpd_normalize(tok.id, tok.text, tok.text_len, mode, &ntext, &nlen);
            uint32_t crc = phpcpd_crc32((const unsigned char *)ntext, nlen);

            unsigned char *rec = ft->signature + n * 5;
            rec[0] = (unsigned char)(tok.id & 0xFF);
            rec[1] = (unsigned char)((crc >> 24) & 0xFF);   /* pack('N', crc) */
            rec[2] = (unsigned char)((crc >> 16) & 0xFF);
            rec[3] = (unsigned char)((crc >> 8) & 0xFF);
            rec[4] = (unsigned char)(crc & 0xFF);

            n++;
        }

        last_token_line = tok.line;   /* updated for ALL array tokens */
    }

    phptok_free(t);
    ft->token_count = n;
    ft->signature_len = n * 5;
    return ft;
}

void filetokens_free(filetokens *ft) {
    if (!ft) {
        return;
    }
    free(ft->signature);
    free(ft->token_lines);
    free(ft->token_real_lines);
    free(ft);
}
