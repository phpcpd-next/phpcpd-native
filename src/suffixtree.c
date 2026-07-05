#include "suffixtree.h"

#include "phptok.h"
#include "phptok_tokens.h"

#include <stdlib.h>
#include <string.h>

/* Sentinel hash: PHP uses random_int(0, PHP_INT_MAX), a 63-bit value that
 * never collides with a 32-bit crc32. A fixed value >= 2^32 is equivalent and
 * deterministic; its exact value never affects results (only hash bucketing). */
#define SENTINEL_HASH 0x100000001ULL

/* ------------------------------------------------------------------ word --- */
typedef struct {
    uint64_t hash;
    int      is_sentinel;
    int      line;
    int      file_idx;
    int      token_code;
    int      structural;  /* precomputed is_structural(token_code) — hot in sub_cost */
    char    *content;    /* normalized content, for occurrencesDiffer */
} wtok;

struct suffixtree_builder {
    normalize_mode mode;
    wtok  *word;
    size_t n, cap;
    char **files;
    size_t nfiles, files_cap;
    long   total_lines;   /* sum of substr_count(content,"\n") per file */
};

/* --------------------------------------------- SuffixTreeHashTable (edges) --- */
typedef struct {
    int      table_size;
    int     *key_nodes;
    uint64_t *key_char;      /* token hash for occupied slots */
    char    *used;
    int     *result_nodes;
} sthash;

static const long ALLOWED_SIZES[] = {
    53, 97, 193, 389, 769, 1543, 3079, 6151, 12289, 24593, 49157, 98317,
    196613, 393241, 786433, 1572869, 3145739, 6291469, 12582917, 25165843,
    50331653, 100663319, 201326611, 402653189, 805306457, 1610612741L,
};

static sthash *sthash_new(long num_nodes) {
    long min_size = (long)(1.5 * (double)num_nodes) + 1;   /* ceil(1.5*n) */
    /* ceil: recompute precisely */
    min_size = (num_nodes * 3 + 1) / 2;
    int si = 0;
    while (ALLOWED_SIZES[si] < min_size) si++;
    sthash *h = (sthash *)calloc(1, sizeof *h);
    h->table_size = (int)ALLOWED_SIZES[si];
    h->key_nodes = (int *)calloc((size_t)h->table_size, sizeof(int));
    h->key_char = (uint64_t *)calloc((size_t)h->table_size, sizeof(uint64_t));
    h->used = (char *)calloc((size_t)h->table_size, 1);
    h->result_nodes = (int *)calloc((size_t)h->table_size, sizeof(int));
    return h;
}

static void sthash_free(sthash *h) {
    if (!h) return;
    free(h->key_nodes); free(h->key_char); free(h->used); free(h->result_nodes); free(h);
}

static int pos_mod(long x, int ts) {
    long r = x % ts;
    if (r < 0) r += ts;
    return (int)r;
}

static int sthash_find(sthash *h, int key_node, uint64_t char_hash) {
    long primary = (long)(char_hash ^ (uint64_t)(13 * (long)key_node));
    int pos = pos_mod(primary, h->table_size);
    int secondary = pos_mod((long)(char_hash ^ (uint64_t)(1025 * (long)key_node)), h->table_size);
    if (secondary == 0) secondary = 2;
    while (h->used[pos]) {
        if (h->key_nodes[pos] == key_node && h->key_char[pos] == char_hash) {
            break;
        }
        pos = (pos + secondary) % h->table_size;
    }
    return pos;
}

static int sthash_get(sthash *h, int key_node, uint64_t char_hash) {
    int pos = sthash_find(h, key_node, char_hash);
    if (!h->used[pos]) return -1;
    return h->result_nodes[pos];
}

static void sthash_put(sthash *h, int key_node, uint64_t char_hash, int result_node) {
    int pos = sthash_find(h, key_node, char_hash);
    if (!h->used[pos]) {
        h->used[pos] = 1;
        h->key_char[pos] = char_hash;
        h->key_nodes[pos] = key_node;
    }
    h->result_nodes[pos] = result_node;
}

/* ------------------------------------------------------ PairList (int,int) --- */
typedef struct { int *first, *second; int size, cap; } pairlist;

static pairlist *pl_new(void) { return (pairlist *)calloc(1, sizeof(pairlist)); }
static void pl_add(pairlist *p, int a, int b) {
    if (p->size == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 8;
        p->first = (int *)realloc(p->first, (size_t)p->cap * sizeof(int));
        p->second = (int *)realloc(p->second, (size_t)p->cap * sizeof(int));
    }
    p->first[p->size] = a; p->second[p->size] = b; p->size++;
}
static void pl_free(pairlist *p) { if (p) { free(p->first); free(p->second); free(p); } }

/* --------------------------------------------------------------- CloneInfo --- */
typedef struct {
    int       length;
    int       position;
    int       occurrences;
    pairlist *other;
} clone_info;

typedef struct { clone_info *items; int count, cap; } ci_list;

/* ----------------------------------------------------------- the whole tree --- */
typedef struct {
    const wtok *word;
    int    size;              /* count(word) incl. sentinel */
    int    INFTY;
    int    num_nodes;
    int   *node_begin, *node_end, *suffix_link;
    sthash *next_node;
    int   *child_first, *child_next, *child_node;
    int    child_cap;
    /* construction state */
    int    current_node, ref_begin, explicit_node;
    /* ACDST */
    int    min_length, head_equality;
    int   *leaf_count;
    int    INDEX_SPREAD;
    int    MAX_LENGTH;
    ci_list *clone_infos;     /* size+1 buckets */
    int    *ed;               /* flat (ed_dim x ed_dim) edit-distance matrix */
    int     ed_dim;           /* grows (monotonic) to the largest node seen */
    /* pairlist arena to free at end */
    pairlist **arena;
    int    arena_count, arena_cap;
} acdst;

static int is_structural(int code) {
    switch (code) {
        case T_IF: case T_ELSE: case T_ELSEIF: case T_WHILE: case T_DO:
        case T_FOR: case T_FOREACH: case T_SWITCH: case T_CASE: case T_DEFAULT:
        case T_BREAK: case T_CONTINUE: case T_RETURN: case T_THROW: case T_TRY:
        case T_CATCH: case T_FINALLY: case T_MATCH: case T_GOTO: case T_FUNCTION:
        case T_CLASS: case T_INTERFACE: case T_TRAIT: case T_ENUM:
            return 1;
        default: return 0;
    }
}

static int sub_cost(const wtok *a, const wtok *b) {
    if (a->hash == b->hash) return 0;
    return (a->structural || b->structural) ? 2 : 1;   /* precomputed flags */
}

/* --- Ukkonen construction (SuffixTree) --- */
static void st_canonize(acdst *t, int ref_end);

static int st_test_and_split(acdst *t, int ref_end, const wtok *next_char) {
    if (t->current_node < 0) return 1;
    if (ref_end <= t->ref_begin) {
        if (sthash_get(t->next_node, t->current_node, next_char->hash) < 0) {
            t->explicit_node = t->current_node;
            return 0;
        }
        return 1;
    }
    int next = sthash_get(t->next_node, t->current_node, t->word[t->ref_begin].hash);
    const wtok *cmp = &t->word[t->node_begin[next] + ref_end - t->ref_begin];
    if (next_char->hash == cmp->hash) {   /* equals() */
        return 1;
    }
    t->explicit_node = t->num_nodes++;
    t->node_begin[t->explicit_node] = t->node_begin[next];
    t->node_end[t->explicit_node] = t->node_begin[next] + ref_end - t->ref_begin;
    sthash_put(t->next_node, t->current_node, t->word[t->ref_begin].hash, t->explicit_node);
    t->node_begin[next] += ref_end - t->ref_begin;
    sthash_put(t->next_node, t->explicit_node, t->word[t->node_begin[next]].hash, next);
    return 0;
}

static void st_update(acdst *t, int char_pos) {
    int last_node = 0;
    while (!st_test_and_split(t, char_pos, &t->word[char_pos])) {
        int new_node = t->num_nodes++;
        t->node_begin[new_node] = char_pos;
        t->node_end[new_node] = t->INFTY;
        sthash_put(t->next_node, t->explicit_node, t->word[char_pos].hash, new_node);
        if (last_node != 0) t->suffix_link[last_node] = t->explicit_node;
        last_node = t->explicit_node;
        t->current_node = t->suffix_link[t->current_node];
        st_canonize(t, char_pos);
    }
    if (last_node != 0) t->suffix_link[last_node] = t->current_node;
}

static void st_canonize(acdst *t, int ref_end) {
    if (t->current_node == -1) {
        t->current_node = 0;
        t->ref_begin++;
    }
    if (ref_end <= t->ref_begin) return;
    int next = sthash_get(t->next_node, t->current_node, t->word[t->ref_begin].hash);
    while (t->node_end[next] - t->node_begin[next] <= ref_end - t->ref_begin) {
        t->ref_begin += t->node_end[next] - t->node_begin[next];
        t->current_node = next;
        if (ref_end > t->ref_begin) {
            next = sthash_get(t->next_node, t->current_node, t->word[t->ref_begin].hash);
        } else {
            break;
        }
    }
}

/* extractChildLists: build child adjacency from the edge hash table */
static void st_extract_child_lists(acdst *t) {
    t->child_cap = t->num_nodes;
    t->child_first = (int *)malloc((size_t)t->num_nodes * sizeof(int));
    t->child_next = (int *)malloc((size_t)t->num_nodes * sizeof(int));
    t->child_node = (int *)malloc((size_t)t->num_nodes * sizeof(int));
    for (int i = 0; i < t->num_nodes; i++) t->child_first[i] = -1;
    sthash *h = t->next_node;
    int free_i = 0;
    for (int i = 0; i < h->table_size; i++) {
        if (h->used[i]) {
            t->child_node[free_i] = h->result_nodes[i];
            t->child_next[free_i] = t->child_first[h->key_nodes[i]];
            t->child_first[h->key_nodes[i]] = free_i++;
        }
    }
}

/* iterative post-order leaf counting */
static void st_init_leaf_count(acdst *t, int root) {
    typedef struct { int node, processed; } fr;
    fr *stack = (fr *)malloc(sizeof(fr) * 64);
    int scap = 64, sp = 0;
    stack[sp++] = (fr){root, 0};
    while (sp > 0) {
        fr cur = stack[--sp];
        if (cur.processed) {
            t->leaf_count[cur.node] = 0;
            for (int e = t->child_first[cur.node]; e >= 0; e = t->child_next[e]) {
                t->leaf_count[cur.node] += t->leaf_count[t->child_node[e]];
            }
            if (t->leaf_count[cur.node] == 0) t->leaf_count[cur.node] = 1;
        } else {
            if (sp + 1 >= scap) { scap *= 2; stack = (fr *)realloc(stack, sizeof(fr) * scap); }
            stack[sp++] = (fr){cur.node, 1};
            for (int e = t->child_first[cur.node]; e >= 0; e = t->child_next[e]) {
                if (sp + 1 >= scap) { scap *= 2; stack = (fr *)realloc(stack, sizeof(fr) * scap); }
                stack[sp++] = (fr){t->child_node[e], 0};
            }
        }
    }
    free(stack);
}

/* Flat (dim x dim) edit-distance matrix. The DP writes every cell before it is
 * read (boundaries explicitly, interior in order), so growth need not preserve
 * contents. dim grows monotonically to the largest node word length seen — a
 * single index+multiply per cell instead of a function call + lazy-alloc branch
 * (this was the top profile hotspot). */
static void ensure_ed(acdst *t, int need_dim) {
    if (need_dim > t->ed_dim) {
        free(t->ed);
        t->ed_dim = need_dim;
        t->ed = (int *)malloc((size_t)need_dim * (size_t)need_dim * sizeof(int));
    }
}
#define ED(t, i, j) ((t)->ed[(size_t)(i) * (size_t)(t)->ed_dim + (size_t)(j)])

static int st_may_not_match(const wtok *tok) { return tok->is_sentinel; }

static int fill_ed(acdst *t, int i, int j, int i_off, int j_off) {
    const wtok *ic = &t->word[i_off + i - 1];
    const wtok *jc = &t->word[j_off + j - 1];
    int insert_delete = 1 + (ED(t, i - 1, j) < ED(t, i, j - 1) ? ED(t, i - 1, j) : ED(t, i, j - 1));
    int change = ED(t, i - 1, j - 1) + sub_cost(ic, jc);
    int v = insert_delete < change ? insert_delete : change;
    ED(t, i, j) = v;
    return v;
}

static int calc_max_length(acdst *t, int word_start, int word_position, int node,
                           int max_errors, int cur_node_word_length) {
    ensure_ed(t, cur_node_word_length + 1);   /* indices reach cur_node_word_length */
    ED(t, 0, 0) = 0;
    int cur = 1;
    for (; cur <= cur_node_word_length; cur++) {
        int best = cur;
        ED(t, 0, cur) = cur;
        ED(t, cur, 0) = cur;
        if (word_position + cur >= t->size) break;
        const wtok *ichar = &t->word[word_position + cur - 1];
        const wtok *jchar = &t->word[t->node_begin[node] + cur - 1];
        if (st_may_not_match(ichar) || st_may_not_match(jchar)) break;

        int low_k = cur - max_errors;
        if (low_k > 1) {
            ED(t, low_k - 1, cur) = max_errors + 1;
            ED(t, cur, low_k - 1) = max_errors + 1;
        } else {
            low_k = 1;
        }
        for (int k = low_k; k < cur; k++) {
            int v = fill_ed(t, k, cur, word_position, t->node_begin[node]);
            if (v < best) best = v;
        }
        for (int k = low_k; k < cur; k++) {
            int v = fill_ed(t, cur, k, word_position, t->node_begin[node]);
            if (v < best) best = v;
        }
        {
            int v = fill_ed(t, cur, cur, word_position, t->node_begin[node]);
            if (v < best) best = v;
        }
        if (best > max_errors ||
            (word_position - word_start + cur <= t->head_equality && best > 0)) {
            break;
        }
    }
    cur--;
    return cur;
}

/* pairlist arena */
static pairlist *arena_pairlist(acdst *t) {
    if (t->arena_count == t->arena_cap) {
        t->arena_cap = t->arena_cap ? t->arena_cap * 2 : 64;
        t->arena = (pairlist **)realloc(t->arena, (size_t)t->arena_cap * sizeof(pairlist *));
    }
    pairlist *p = pl_new();
    t->arena[t->arena_count++] = p;
    return p;
}

static void ci_push(ci_list *l, clone_info ci) {
    if (l->count == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 4;
        l->items = (clone_info *)realloc(l->items, (size_t)l->cap * sizeof(clone_info));
    }
    l->items[l->count++] = ci;
}

static int ci_dominates(const clone_info *a, const clone_info *b, int later) {
    return (a->length - later >= b->length) && (a->occurrences >= b->occurrences);
}

static void find_remaining(acdst *t, pairlist *positions, int node_word_length,
                           int current_node, int distance, int word_start) {
    for (int nn = t->child_first[current_node]; nn >= 0; nn = t->child_next[nn]) {
        int node = t->child_node[nn];
        find_remaining(t, positions, node_word_length, node,
                       distance + t->node_end[node] - t->node_begin[node], word_start);
    }
    if (t->child_first[current_node] < 0) {
        int start = t->size - distance - node_word_length;
        if (start != word_start) {
            pl_add(positions, start, node_word_length);
        }
    }
}

static void report_clone(acdst *t, int word_begin, int word_end, int current_node,
                         int node_word_pos, int node_word_length) {
    int length = word_end - word_begin;
    if (length < t->min_length || node_word_length < t->min_length) return;

    pairlist *other = arena_pairlist(t);
    find_remaining(t, other, node_word_length, current_node,
                   t->node_end[current_node] - t->node_begin[current_node] - node_word_pos,
                   word_begin);
    int occurrences = 1 + other->size;

    /* dominance suppression */
    int lo = word_begin - t->INDEX_SPREAD + 1;
    if (lo < 0) lo = 0;
    clone_info new_info = { length, word_begin, occurrences, other };
    for (int index = lo; index <= word_begin; index++) {
        ci_list *existing = &t->clone_infos[index];
        for (int c = 0; c < existing->count; c++) {
            if (ci_dominates(&existing->items[c], &new_info, word_begin - index)) {
                return;
            }
        }
    }

    for (int i = word_begin; i < word_end; i += t->INDEX_SPREAD) {
        clone_info ci = { length - (i - word_begin), word_begin, occurrences, other };
        ci_push(&t->clone_infos[i], ci);
    }
    for (int clone = 0; clone < other->size; clone++) {
        int start = other->first[clone];
        int other_length = other->second[clone];
        for (int i = 0; i < other_length; i += t->INDEX_SPREAD) {
            clone_info ci = { other_length - i, word_begin, occurrences, other };
            ci_push(&t->clone_infos[start + i], ci);
        }
    }
}

static int match_word(acdst *t, int word_start, int word_position, int node,
                      int node_word_length, int max_errors) {
    if (t->leaf_count[node] == 1 && t->node_begin[node] == word_position) return 0;

    int cur_node_word_length = t->node_end[node] - t->node_begin[node];
    if (cur_node_word_length > t->MAX_LENGTH - 1) cur_node_word_length = t->MAX_LENGTH - 1;

    int current_length = calc_max_length(t, word_start, word_position, node,
                                         max_errors, cur_node_word_length);
    if (current_length == 0) return 0;

    int best = max_errors + 42, i_best = 0, j_best = 0;
    int k_max = current_length < max_errors ? current_length : max_errors;
    for (int k = 0; k <= k_max; k++) {
        int i = current_length - k, j = current_length;
        if (ED(t, i, j) < best) { best = ED(t, i, j); i_best = i; j_best = j; }
        i = current_length; j = current_length - k;
        if (ED(t, i, j) < best) { best = ED(t, i, j); i_best = i; j_best = j; }
    }

    while (word_position + i_best < t->size &&
           j_best < cur_node_word_length &&
           (word_position + i_best) != (t->node_begin[node] + j_best) &&
           t->word[word_position + i_best].hash == t->word[t->node_begin[node] + j_best].hash) {
        i_best++; j_best++;
    }

    int num_reported = 0;
    if (current_length == cur_node_word_length) {
        for (int e = t->child_first[node]; e >= 0; e = t->child_next[e]) {
            if (match_word(t, word_start, word_position + i_best, t->child_node[e],
                           node_word_length + j_best, max_errors - best)) {
                num_reported++;
            }
        }
    }
    if (num_reported == 1) return 1;

    while (i_best > 0 && j_best > 0 &&
           !(t->word[word_position + i_best - 1].hash == t->word[t->node_begin[node] + j_best - 1].hash)) {
        if (i_best > 1 && t->word[word_position + i_best - 2].hash == t->word[t->node_begin[node] + j_best - 1].hash) {
            i_best--;
        } else if (j_best > 1 && t->word[word_position + i_best - 1].hash == t->word[t->node_begin[node] + j_best - 2].hash) {
            j_best--;
        } else {
            i_best--; j_best--;
        }
    }

    if (i_best > 0 && j_best > 0) {
        num_reported++;
        report_clone(t, word_start, word_position + i_best, node, j_best, node_word_length + j_best);
    }
    return num_reported > 0;
}

/* dedup map: line -> best clone_info (insertion-ordered) */
typedef struct { int line; clone_info *ci; } map_slot;

static int find_clones_cmp(const void *pa, const void *pb) {
    const map_slot *a = (const map_slot *)pa;
    const map_slot *b = (const map_slot *)pb;
    if (b->ci->length != a->ci->length) return b->ci->length - a->ci->length;
    return 0; /* stability handled by carrying original index below */
}

/* stable sort wrapper: attach original index */
typedef struct { clone_info *ci; int idx; } ordered_ci;
static int ordered_cmp(const void *pa, const void *pb) {
    const ordered_ci *a = (const ordered_ci *)pa;
    const ordered_ci *b = (const ordered_ci *)pb;
    if (b->ci->length != a->ci->length) return b->ci->length - a->ci->length;
    return a->idx - b->idx;   /* preserve insertion order for ties (usort is stable) */
}

/* returns malloc'd array of clone_info* (deduped, sorted), sets *out_count */
static clone_info **find_clones(acdst *t, int min_length, int max_errors, int head_equality,
                                int *out_count) {
    t->min_length = min_length;
    t->head_equality = head_equality;

    for (int i = 0; i < t->size; i++) {
        int node = sthash_get(t->next_node, 0, t->word[i].hash);
        if (node < 0 || t->leaf_count[node] <= 1) continue;
        int length = t->node_end[node] - t->node_begin[node];
        int num_reported = 0;
        for (int e = t->child_first[node]; e >= 0; e = t->child_next[e]) {
            if (match_word(t, i, i + length, t->child_node[e], length, max_errors)) {
                num_reported++;
            }
        }
        if (length >= t->min_length && num_reported != 1) {
            report_clone(t, i, i + length, node, length, length);
        }
    }

    /* dedup by token line, keeping the longest; insertion-ordered */
    map_slot *slots = NULL;
    int nslots = 0, cslots = 0;
    /* line->slot index via a small open hash (line numbers are small ints) */
    for (int index = 0; index <= t->size; index++) {
        ci_list *l = &t->clone_infos[index];
        for (int c = 0; c < l->count; c++) {
            clone_info *ci = &l->items[c];
            if (ci->length > min_length) {
                int line = t->word[ci->position].line;
                int found = -1;
                for (int s = 0; s < nslots; s++) {
                    if (slots[s].line == line) { found = s; break; }
                }
                if (found < 0) {
                    if (nslots == cslots) { cslots = cslots ? cslots * 2 : 64;
                        slots = (map_slot *)realloc(slots, (size_t)cslots * sizeof(map_slot)); }
                    slots[nslots].line = line; slots[nslots].ci = ci; nslots++;
                } else if (ci->length > slots[found].ci->length) {
                    slots[found].ci = ci;
                }
            }
        }
    }

    ordered_ci *ord = (ordered_ci *)malloc((size_t)(nslots ? nslots : 1) * sizeof(ordered_ci));
    for (int s = 0; s < nslots; s++) { ord[s].ci = slots[s].ci; ord[s].idx = s; }
    qsort(ord, (size_t)nslots, sizeof(ordered_ci), ordered_cmp);

    clone_info **out = (clone_info **)malloc((size_t)(nslots ? nslots : 1) * sizeof(clone_info *));
    for (int s = 0; s < nslots; s++) out[s] = ord[s].ci;
    *out_count = nslots;
    free(ord); free(slots);
    (void)find_clones_cmp;
    return out;
}

/* --------------------------------------------------------------- builder --- */
suffixtree_builder *stb_new(normalize_mode mode) {
    suffixtree_builder *b = (suffixtree_builder *)calloc(1, sizeof *b);
    b->mode = mode;
    return b;
}

static int stb_file_index(suffixtree_builder *b, const char *file) {
    for (size_t i = 0; i < b->nfiles; i++) {
        if (strcmp(b->files[i], file) == 0) return (int)i;
    }
    if (b->nfiles == b->files_cap) {
        b->files_cap = b->files_cap ? b->files_cap * 2 : 16;
        b->files = (char **)realloc(b->files, b->files_cap * sizeof(char *));
    }
    b->files[b->nfiles] = strdup(file);
    return (int)b->nfiles++;
}

static void stb_push(suffixtree_builder *b, wtok tk) {
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 1024;
        b->word = (wtok *)realloc(b->word, b->cap * sizeof(wtok));
    }
    b->word[b->n++] = tk;
}

void stb_add_file(suffixtree_builder *b, const char *file, const char *src, size_t len) {
    for (size_t i = 0; i < len; i++) if (src[i] == '\n') b->total_lines++;
    int fidx = stb_file_index(b, file);

    phptok_tokenizer *t = phptok_new(src, len);
    if (!t) return;
    phptok_token tok;
    while (phptok_next(t, &tok)) {
        if (tok.id < 256 || phpcpd_is_ignored(tok.id)) continue;
        const char *ntext; size_t nlen;
        phpcpd_normalize(tok.id, tok.text, tok.text_len, b->mode, &ntext, &nlen);
        wtok w;
        w.hash = phpcpd_crc32((const unsigned char *)ntext, nlen);
        w.is_sentinel = 0;
        w.line = tok.line;
        w.file_idx = fidx;
        w.token_code = tok.id;
        w.structural = is_structural(tok.id);
        w.content = (char *)malloc(nlen + 1);
        memcpy(w.content, ntext, nlen); w.content[nlen] = '\0';
        stb_push(b, w);
    }
    phptok_free(t);
}

static int occurrences_differ(suffixtree_builder *b, int start_a, int start_b, int length) {
    int n = (int)b->n;
    for (int i = 0; i < length; i++) {
        int ia = start_a + i, ib = start_b + i;
        int a_null = ia >= n, b_null = ib >= n;
        int a_sent = !a_null && b->word[ia].is_sentinel;
        int b_sent = !b_null && b->word[ib].is_sentinel;
        if (a_null || b_null || a_sent || b_sent) {
            if (a_null && b_null) return 0;
            if (a_null != b_null) return 1;
            return ia != ib ? 1 : 0;   /* object identity: $a !== $b */
        }
        if (strcmp(b->word[ia].content, b->word[ib].content) != 0) return 1;
    }
    return 0;
}

void stb_finish(suffixtree_builder *b, clone_map *map,
                int min_tokens, int min_lines, int edit_distance, int head_equality) {
    (void)min_lines;
    clone_map_add_to_lines(map, (int)b->total_lines);
    if (b->n == 0) return;

    /* append sentinel */
    wtok sent = { SENTINEL_HASH, 1, -1, -1, -1, 0, NULL };
    sent.content = strdup("<no token content>");
    stb_push(b, sent);

    acdst t;
    memset(&t, 0, sizeof t);
    t.word = b->word;
    t.size = (int)b->n;
    t.INFTY = t.size;
    t.INDEX_SPREAD = 10;
    t.MAX_LENGTH = 4096;

    int expected_nodes = 2 * t.size;
    t.node_begin = (int *)calloc((size_t)expected_nodes, sizeof(int));
    t.node_end = (int *)calloc((size_t)expected_nodes, sizeof(int));
    t.suffix_link = (int *)calloc((size_t)expected_nodes, sizeof(int));
    t.next_node = sthash_new(expected_nodes);

    /* createRootNode */
    t.num_nodes = 1;
    t.node_begin[0] = 0; t.node_end[0] = 0; t.suffix_link[0] = -1;
    for (int i = 0; i < t.size; i++) { st_update(&t, i); st_canonize(&t, i + 1); }

    st_extract_child_lists(&t);
    t.leaf_count = (int *)calloc((size_t)t.num_nodes, sizeof(int));
    st_init_leaf_count(&t, 0);

    t.clone_infos = (ci_list *)calloc((size_t)(t.size + 1), sizeof(ci_list));

    int nci = 0;
    clone_info **cis = find_clones(&t, min_tokens, edit_distance, head_equality, &nci);

    /* post-process (SuffixTreeStrategy::postProcess) */
    for (int ii = 0; ii < nci; ii++) {
        clone_info *ci = cis[ii];
        const wtok *start = &b->word[ci->position];
        for (int oc = 0; oc < ci->other->size; oc++) {
            int other_start = ci->other->first[oc];
            const wtok *tt = &b->word[other_start];

            int last_index = ci->position + ci->length - 1;
            while (last_index > ci->position &&
                   (b->word[last_index].is_sentinel || b->word[last_index].file_idx != start->file_idx)) {
                last_index--;
            }
            int lines = b->word[last_index].line - start->line;
            if (lines < 1) continue;

            int gapped = occurrences_differ(b, ci->position, other_start, ci->length);
            clone_map_add(map,
                          b->files[start->file_idx], start->line,
                          b->files[tt->file_idx], tt->line,
                          lines, other_start + 1 - ci->position, gapped);
        }
    }

    /* cleanup */
    free(cis);
    for (int i = 0; i <= t.size; i++) free(t.clone_infos[i].items);
    free(t.clone_infos);
    for (int i = 0; i < t.arena_count; i++) pl_free(t.arena[i]);
    free(t.arena);
    free(t.ed);
    free(t.leaf_count);
    free(t.child_first); free(t.child_next); free(t.child_node);
    sthash_free(t.next_node);
    free(t.node_begin); free(t.node_end); free(t.suffix_link);
}

void stb_free(suffixtree_builder *b) {
    if (!b) return;
    for (size_t i = 0; i < b->n; i++) free(b->word[i].content);
    free(b->word);
    for (size_t i = 0; i < b->nfiles; i++) free(b->files[i]);
    free(b->files);
    free(b);
}
