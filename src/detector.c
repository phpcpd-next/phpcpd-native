#include "detector.h"
#include "md5.h"

#include <stdlib.h>
#include <string.h>

/* window-hash entry: 8-byte md5 prefix -> first-occurrence (file, real line) */
typedef struct {
    uint64_t     key;
    const char  *file;
    int          line;
    int          used;
} wh_entry;

struct detector {
    wh_entry *slots;
    size_t    cap;      /* power of two */
    size_t    count;
};

detector *detector_new(void) {
    detector *d = (detector *)calloc(1, sizeof *d);
    d->cap = 1 << 16;
    d->slots = (wh_entry *)calloc(d->cap, sizeof(wh_entry));
    return d;
}

void detector_free(detector *d) {
    if (!d) return;
    free(d->slots);
    free(d);
}

static void wh_grow(detector *d);

static wh_entry *wh_slot(detector *d, uint64_t key) {
    size_t mask = d->cap - 1;
    size_t i = (size_t)(key ^ (key >> 33)) & mask;
    while (d->slots[i].used && d->slots[i].key != key) {
        i = (i + 1) & mask;
    }
    return &d->slots[i];
}

static int wh_contains(detector *d, uint64_t key, const char **file, int *line) {
    wh_entry *e = wh_slot(d, key);
    if (e->used) {
        if (file) *file = e->file;
        if (line) *line = e->line;
        return 1;
    }
    return 0;
}

static void wh_insert(detector *d, uint64_t key, const char *file, int line) {
    if ((d->count + 1) * 10 >= d->cap * 7) {   /* keep load < 0.7 */
        wh_grow(d);
    }
    wh_entry *e = wh_slot(d, key);
    if (!e->used) {
        e->used = 1;
        e->key = key;
        e->file = file;
        e->line = line;
        d->count++;
    }
}

static void wh_grow(detector *d) {
    size_t old_cap = d->cap;
    wh_entry *old = d->slots;
    d->cap <<= 1;
    d->slots = (wh_entry *)calloc(d->cap, sizeof(wh_entry));
    d->count = 0;
    for (size_t i = 0; i < old_cap; i++) {
        if (old[i].used) {
            wh_insert(d, old[i].key, old[i].file, old[i].line);
        }
    }
    free(old);
}

static uint64_t window_key(const unsigned char *sig, int token_nr, int min_tokens) {
    unsigned char digest[16];
    md5(sig + (size_t)token_nr * 5, (size_t)min_tokens * 5, digest);
    uint64_t key;
    memcpy(&key, digest, 8);   /* first 8 bytes, as substr(md5(...,true),0,8) */
    return key;
}

/* Port of recordCloneIfValid(). token_nr is the loop counter at call time. */
static void record_clone(detector *d, const char *file, const filetokens *ft,
                         clone_map *map, int min_tokens, int min_lines,
                         uint64_t first_key, int first_line, int first_real_line,
                         int first_token, int token_nr) {
    const char *file_a = NULL;
    int first_line_a = 0;
    wh_contains(d, first_key, &file_a, &first_line_a);

    int last_token     = (token_nr - 1) + min_tokens - 1;
    int last_line      = ft->token_lines[last_token];
    int last_real_line = ft->token_real_lines[last_token];
    int num_lines      = last_line + 1 - first_line;
    int real_num_lines = last_real_line + 1 - first_real_line;

    if (num_lines >= min_lines &&
        (strcmp(file_a, file) != 0 || first_line_a != first_real_line)) {
        clone_map_add(map, file_a, first_line_a, file, first_real_line,
                      real_num_lines, last_token + 1 - first_token, 0);
    }
}

void detector_process_file(detector *d, const char *file,
                           const filetokens *ft, clone_map *map,
                           int min_tokens, int min_lines) {
    clone_map_add_to_lines(map, ft->number_of_lines);

    const int   count = (int)ft->token_count;
    const int  *tl    = ft->token_lines;
    const int  *trl   = ft->token_real_lines;
    const unsigned char *sig = ft->signature;

    int      first_line = 0, first_real_line = 0, first_token = 0;
    uint64_t first_key  = 0;
    int      found      = 0;
    int      token_nr   = 0;

    while (token_nr <= count - min_tokens) {
        int line      = tl[token_nr];
        int real_line = trl[token_nr];
        uint64_t key  = window_key(sig, token_nr, min_tokens);

        if (wh_contains(d, key, NULL, NULL)) {
            found = 1;
            if (first_line == 0) {   /* faithful sentinel — see DefaultStrategy::scan */
                first_line = line;
                first_real_line = real_line;
                first_key = key;
                first_token = token_nr;
            }
        } else {
            if (found) {
                record_clone(d, file, ft, map, min_tokens, min_lines,
                             first_key, first_line, first_real_line, first_token, token_nr);
                found = 0;
                first_line = 0;
            }
            wh_insert(d, key, file, real_line);
        }
        token_nr++;
    }

    if (found) {
        record_clone(d, file, ft, map, min_tokens, min_lines,
                     first_key, first_line, first_real_line, first_token, token_nr);
    }
}
