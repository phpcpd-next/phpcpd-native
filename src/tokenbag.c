#include "tokenbag.h"

#include "phptok.h"
#include "phptok_tokens.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------- signature interner --- */
/* Signatures are strings "code:content"; intern them to ints so bags, the
 * inverted index, stopwords and overlap are all integer operations. */
typedef struct {
    char **strs;      /* id -> owned string */
    int    count, cap;
    int   *buckets;   /* open addressing: stores id+1, 0 = empty */
    int    bcap;      /* power of two */
} interner;

static unsigned long str_hash(const char *s, size_t n) {
    unsigned long h = 1469598103934665603UL;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 1099511628211UL; }
    return h;
}

static void interner_init(interner *in) {
    memset(in, 0, sizeof *in);
    in->bcap = 1024;
    in->buckets = (int *)calloc((size_t)in->bcap, sizeof(int));
}

static void interner_rehash(interner *in) {
    int old = in->bcap;
    in->bcap <<= 1;
    int *nb = (int *)calloc((size_t)in->bcap, sizeof(int));
    unsigned long mask = (unsigned long)in->bcap - 1;
    for (int i = 0; i < old; i++) {
        int v = in->buckets[i];
        if (!v) continue;
        const char *s = in->strs[v - 1];
        unsigned long p = str_hash(s, strlen(s)) & mask;
        while (nb[p]) p = (p + 1) & mask;
        nb[p] = v;
    }
    free(in->buckets);
    in->buckets = nb;
}

static int intern(interner *in, const char *s, size_t n) {
    if ((in->count + 1) * 10 >= in->bcap * 7) interner_rehash(in);
    unsigned long mask = (unsigned long)in->bcap - 1;
    unsigned long p = str_hash(s, n) & mask;
    while (in->buckets[p]) {
        int id = in->buckets[p] - 1;
        if (strlen(in->strs[id]) == n && memcmp(in->strs[id], s, n) == 0) return id;
        p = (p + 1) & mask;
    }
    if (in->count == in->cap) {
        in->cap = in->cap ? in->cap * 2 : 1024;
        in->strs = (char **)realloc(in->strs, (size_t)in->cap * sizeof(char *));
    }
    char *copy = (char *)malloc(n + 1);
    memcpy(copy, s, n); copy[n] = '\0';
    int id = in->count++;
    in->strs[id] = copy;
    in->buckets[p] = id + 1;
    return id;
}

/* ------------------------------------------------------------------ block --- */
typedef struct {
    int  file_idx, start_line, end_line, size;
    int *sig_ids;   /* distinct signatures, first-occurrence order */
    int *counts;
    int  nbag, bagcap;
} block;

struct tokenbag_builder {
    normalize_mode mode;
    interner in;
    block  *blocks;
    int     nblocks, bcap;
    char  **files;
    int     nfiles, fcap;
    long    total_lines;

    /* per-block bag builder: generation-stamped sig -> list index */
    int *stamp;     /* sized to interner count */
    int *idxof;
    int  scap;
    int  gen;
};

tokenbag_builder *tbb_new(normalize_mode mode) {
    tokenbag_builder *b = (tokenbag_builder *)calloc(1, sizeof *b);
    b->mode = mode;
    interner_init(&b->in);
    return b;
}

static int tbb_file_index(tokenbag_builder *b, const char *file) {
    for (int i = 0; i < b->nfiles; i++) if (strcmp(b->files[i], file) == 0) return i;
    if (b->nfiles == b->fcap) { b->fcap = b->fcap ? b->fcap * 2 : 16;
        b->files = (char **)realloc(b->files, (size_t)b->fcap * sizeof(char *)); }
    b->files[b->nfiles] = strdup(file);
    return b->nfiles++;
}

static void ensure_stamp(tokenbag_builder *b) {
    if (b->in.count > b->scap) {
        int nc = b->in.count + 1024;
        b->stamp = (int *)realloc(b->stamp, (size_t)nc * sizeof(int));
        b->idxof = (int *)realloc(b->idxof, (size_t)nc * sizeof(int));
        for (int i = b->scap; i < nc; i++) b->stamp[i] = 0;
        b->scap = nc;
    }
}

void tbb_add_file(tokenbag_builder *b, const char *file, const char *src, size_t len,
                  int min_tokens) {
    for (size_t i = 0; i < len; i++) if (src[i] == '\n') b->total_lines++;
    int fidx = tbb_file_index(b, file);

    phptok_tokenizer *t = phptok_new(src, len);
    if (!t) return;

    /* state machine mirroring BlockExtractor: idle | seeking | inbody */
    enum { IDLE, SEEKING, INBODY } state = IDLE;
    int depth = 0, start_line = 0, end_line = 0;

    /* current block bag */
    int *sig_ids = NULL, *counts = NULL, nbag = 0, bagcap = 0, size = 0;

    phptok_token tok;
    while (phptok_next(t, &tok)) {
        if (tok.id >= 256) {                      /* "array" token */
            if (state == IDLE && tok.id == T_FUNCTION) {
                state = SEEKING;
                start_line = tok.line;
            } else if (state == INBODY && !phpcpd_is_ignored(tok.id)) {
                const char *ntext; size_t nlen;
                phpcpd_normalize(tok.id, tok.text, tok.text_len, b->mode, &ntext, &nlen);
                /* signature = decimal(code) . ":" . content */
                char buf[64 + 4096];
                int hn = snprintf(buf, sizeof buf, "%d:", tok.id);
                size_t total = (size_t)hn + nlen;
                char *sig = buf;
                char *heap = NULL;
                if (total + 1 > sizeof buf) { heap = (char *)malloc(total + 1);
                    memcpy(heap, buf, hn); sig = heap; }
                memcpy(sig + hn, ntext, nlen);
                int sid = intern(&b->in, sig, total);
                if (heap) free(heap);

                ensure_stamp(b);
                if (b->stamp[sid] != b->gen) {
                    b->stamp[sid] = b->gen;
                    if (nbag == bagcap) { bagcap = bagcap ? bagcap * 2 : 16;
                        sig_ids = (int *)realloc(sig_ids, (size_t)bagcap * sizeof(int));
                        counts  = (int *)realloc(counts,  (size_t)bagcap * sizeof(int)); }
                    b->idxof[sid] = nbag;
                    sig_ids[nbag] = sid; counts[nbag] = 1; nbag++;
                } else {
                    counts[b->idxof[sid]]++;
                }
                size++;
                end_line = tok.line;
            }
            continue;
        }

        /* single-char token: drive the state machine */
        char c = tok.text_len ? tok.text[0] : 0;
        if (state == SEEKING) {
            if (c == '{') {
                state = INBODY; depth = 1;
                nbag = 0; size = 0; b->gen++;   /* fresh bag */
            } else if (c == ';') {
                state = IDLE;                   /* abstract/interface method */
            }
        } else if (state == INBODY) {
            if (c == '{') {
                depth++;
            } else if (c == '}') {
                depth--;
                if (depth == 0) {
                    if (size >= min_tokens) {
                        if (b->nblocks == b->bcap) { b->bcap = b->bcap ? b->bcap * 2 : 256;
                            b->blocks = (block *)realloc(b->blocks, (size_t)b->bcap * sizeof(block)); }
                        block *bl = &b->blocks[b->nblocks++];
                        bl->file_idx = fidx; bl->start_line = start_line;
                        bl->end_line = end_line; bl->size = size; bl->nbag = nbag;
                        bl->bagcap = nbag;
                        bl->sig_ids = (int *)malloc((size_t)(nbag ? nbag : 1) * sizeof(int));
                        bl->counts  = (int *)malloc((size_t)(nbag ? nbag : 1) * sizeof(int));
                        memcpy(bl->sig_ids, sig_ids, (size_t)nbag * sizeof(int));
                        memcpy(bl->counts,  counts,  (size_t)nbag * sizeof(int));
                    }
                    state = IDLE;
                }
            }
        }
    }
    phptok_free(t);
    free(sig_ids); free(counts);
}

/* small ordered int-set with generation stamp, for candidate discovery */
void tbb_finish(tokenbag_builder *b, clone_map *map, double similarity) {
    clone_map_add_to_lines(map, (int)b->total_lines);
    int n = b->nblocks;
    if (n == 0) return;

    int nsig = b->in.count;

    /* --- stopwords: sig in > 60% of blocks (only when >= 5 blocks) --- */
    char *stop = (char *)calloc((size_t)(nsig ? nsig : 1), 1);
    if (n >= 5) {
        int *df = (int *)calloc((size_t)nsig, sizeof(int));
        for (int i = 0; i < n; i++) {
            block *bl = &b->blocks[i];
            for (int k = 0; k < bl->nbag; k++) df[bl->sig_ids[k]]++;   /* distinct per block */
        }
        for (int s = 0; s < nsig; s++) {
            if ((double)df[s] / (double)n > 0.60) stop[s] = 1;
        }
        free(df);
    }

    /* --- useful sizes: sum of non-stopword counts --- */
    int *sizes = (int *)malloc((size_t)n * sizeof(int));
    for (int i = 0; i < n; i++) {
        block *bl = &b->blocks[i];
        int useful = 0;
        for (int k = 0; k < bl->nbag; k++)
            if (!stop[bl->sig_ids[k]]) useful += bl->counts[k];
        sizes[i] = useful;
    }

    /* --- inverted index: sig -> ascending block list (non-stopword) --- */
    typedef struct { int *items; int count, cap; } ilist;
    ilist *index = (ilist *)calloc((size_t)(nsig ? nsig : 1), sizeof(ilist));
    for (int i = 0; i < n; i++) {
        block *bl = &b->blocks[i];
        for (int k = 0; k < bl->nbag; k++) {
            int s = bl->sig_ids[k];
            if (stop[s]) continue;
            ilist *l = &index[s];
            if (l->count == l->cap) { l->cap = l->cap ? l->cap * 2 : 4;
                l->items = (int *)realloc(l->items, (size_t)l->cap * sizeof(int)); }
            l->items[l->count++] = i;
        }
    }

    /* scatter array for overlap; candidate seen-stamp per i */
    int *scatter = (int *)calloc((size_t)(nsig ? nsig : 1), sizeof(int));
    int *seen = (int *)calloc((size_t)n, sizeof(int));   /* seen[j] == i+1 marks seen for block i */
    int *cand = (int *)malloc((size_t)n * sizeof(int));

    for (int i = 0; i < n; i++) {
        if (sizes[i] == 0) continue;
        block *bi = &b->blocks[i];

        /* candidates: j > i sharing a non-stopword sig, first-seen order */
        int ncand = 0;
        for (int k = 0; k < bi->nbag; k++) {
            int s = bi->sig_ids[k];
            if (stop[s]) continue;
            ilist *l = &index[s];
            for (int m = 0; m < l->count; m++) {
                int j = l->items[m];
                if (j > i && seen[j] != i + 1) { seen[j] = i + 1; cand[ncand++] = j; }
            }
        }

        /* scatter block i's bag for overlap */
        for (int k = 0; k < bi->nbag; k++) scatter[bi->sig_ids[k]] = bi->counts[k];

        for (int ci = 0; ci < ncand; ci++) {
            int j = cand[ci];
            block *bj = &b->blocks[j];
            int max_size = sizes[i] > sizes[j] ? sizes[i] : sizes[j];
            if (max_size == 0) continue;

            /* overlap = multiset intersection over non-stopword sigs (iterate bj) */
            int shared = 0;
            for (int k = 0; k < bj->nbag; k++) {
                int s = bj->sig_ids[k];
                if (stop[s]) continue;
                int a = scatter[s];
                if (a > 0) shared += (a < bj->counts[k] ? a : bj->counts[k]);
            }

            if ((double)shared >= similarity * (double)max_size) {
                clone_map_add(map,
                              b->files[bi->file_idx], bi->start_line,
                              b->files[bj->file_idx], bj->start_line,
                              bi->end_line - bi->start_line, shared, 0);
            }
        }

        /* clear scatter for block i */
        for (int k = 0; k < bi->nbag; k++) scatter[bi->sig_ids[k]] = 0;
    }

    for (int s = 0; s < nsig; s++) free(index[s].items);
    free(index); free(scatter); free(seen); free(cand);
    free(sizes); free(stop);
}

void tbb_free(tokenbag_builder *b) {
    if (!b) return;
    for (int i = 0; i < b->nblocks; i++) { free(b->blocks[i].sig_ids); free(b->blocks[i].counts); }
    free(b->blocks);
    for (int i = 0; i < b->nfiles; i++) free(b->files[i]);
    free(b->files);
    for (int i = 0; i < b->in.count; i++) free(b->in.strs[i]);
    free(b->in.strs); free(b->in.buckets);
    free(b->stamp); free(b->idxof);
    free(b);
}
