#include "clone.h"
#include "md5.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cm_slot { unsigned char id[16]; int used; size_t clone_idx; };
struct pc_slot { char *key; int used; };

/* --- read fileA's source-text range and md5 it, as CodeClone::lines()/id() --- */
static void compute_content_id(const char *path, int start_line, int num_lines,
                               unsigned char out[16]) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        md5((const unsigned char *)"", 0, out);
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); md5((const unsigned char *)"", 0, out); return; }
    char *buf = (char *)malloc((size_t)sz);
    size_t got = buf ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (!buf) { md5((const unsigned char *)"", 0, out); return; }

    /* byte offset where each 1-based line starts (line 1 -> 0). */
    /* content = [ start(start_line) , start(start_line+num_lines) or EOF ). */
    long content_start = -1, content_end = (long)got;
    int line = 1;
    if (start_line == 1) {
        content_start = 0;
    }
    /* target line where content ends (exclusive) */
    int end_line = start_line + num_lines;
    for (size_t i = 0; i < got; i++) {
        if (buf[i] == '\n') {
            line++;
            if (line == start_line) {
                content_start = (long)i + 1;
            }
            if (line == end_line) {
                content_end = (long)i + 1;
                break;
            }
        }
    }
    if (content_start < 0) {           /* start_line past EOF */
        content_start = content_end = 0;
    }
    if (content_end < content_start) {
        content_end = content_start;
    }
    md5((const unsigned char *)(buf + content_start),
        (size_t)(content_end - content_start), out);
    free(buf);
}

/* --- clone participant set (dedup by path:line, insertion order) --- */
static void clone_add_file(code_clone *c, const char *path, int line) {
    for (size_t i = 0; i < c->file_count; i++) {
        if (c->files[i].line == line && strcmp(c->files[i].path, path) == 0) {
            return;
        }
    }
    if (c->file_count == c->file_cap) {
        c->file_cap = c->file_cap ? c->file_cap * 2 : 4;
        c->files = (clone_file *)realloc(c->files, c->file_cap * sizeof(clone_file));
    }
    c->files[c->file_count].path = strdup(path);
    c->files[c->file_count].line = line;
    c->file_count++;
}

void clone_map_init(clone_map *m) {
    memset(m, 0, sizeof *m);
    m->slot_cap = 1024;
    m->slots = (struct cm_slot *)calloc(m->slot_cap, sizeof(struct cm_slot));
    m->participant_cap = 1024;
    m->participants = (struct pc_slot *)calloc(m->participant_cap, sizeof(struct pc_slot));
}

void clone_map_add_to_lines(clone_map *m, int n) {
    m->number_of_lines += n;
}

static uint32_t id_hash(const unsigned char id[16]) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 16; i++) { h ^= id[i]; h *= 16777619u; }
    return h;
}

/* returns clone index for id, or (size_t)-1 if new (and records it at new_idx) */
static size_t cm_find(clone_map *m, const unsigned char id[16]) {
    size_t mask = m->slot_cap - 1;
    size_t i = id_hash(id) & mask;
    while (m->slots[i].used) {
        if (memcmp(m->slots[i].id, id, 16) == 0) {
            return m->slots[i].clone_idx;
        }
        i = (i + 1) & mask;
    }
    return (size_t)-1;
}

static void cm_insert(clone_map *m, const unsigned char id[16], size_t clone_idx) {
    size_t mask = m->slot_cap - 1;
    size_t i = id_hash(id) & mask;
    while (m->slots[i].used) {
        i = (i + 1) & mask;
    }
    memcpy(m->slots[i].id, id, 16);
    m->slots[i].used = 1;
    m->slots[i].clone_idx = clone_idx;
}

/* distinct file-name set (CodeCloneMap::$filesWithClones) */
static void files_with_clones_add(clone_map *m, const char *name) {
    for (size_t i = 0; i < m->files_with_clones_count; i++) {
        if (strcmp(m->files_with_clones[i], name) == 0) {
            return;
        }
    }
    if (m->files_with_clones_count == m->files_with_clones_cap) {
        m->files_with_clones_cap = m->files_with_clones_cap ? m->files_with_clones_cap * 2 : 16;
        m->files_with_clones = (char **)realloc(m->files_with_clones,
                                   m->files_with_clones_cap * sizeof(char *));
    }
    m->files_with_clones[m->files_with_clones_count++] = strdup(name);
}

/* participant accounting (CodeCloneMap::$countedCloneParticipants) */
static int participant_seen_or_add(clone_map *m, const char *path, int line) {
    char key[4096];
    snprintf(key, sizeof key, "%s:%d", path, line);
    /* linear scan is fine at these sizes; keep it simple and correct */
    for (size_t i = 0; i < m->participant_count; i++) {
        if (strcmp(m->participants[i].key, key) == 0) {
            return 1;   /* already counted */
        }
    }
    if (m->participant_count == m->participant_cap) {
        m->participant_cap *= 2;
        m->participants = (struct pc_slot *)realloc(m->participants,
                              m->participant_cap * sizeof(struct pc_slot));
    }
    m->participants[m->participant_count].key = strdup(key);
    m->participants[m->participant_count].used = 1;
    m->participant_count++;
    return 0;   /* newly counted */
}

void clone_map_add(clone_map *m,
                   const char *file_a, int line_a,
                   const char *file_b, int line_b,
                   int number_of_lines, int number_of_tokens, int gapped) {
    unsigned char id[16];
    compute_content_id(file_a, line_a, number_of_lines, id);

    size_t existing = cm_find(m, id);
    code_clone *c;
    if (existing == (size_t)-1) {
        c = (code_clone *)calloc(1, sizeof(code_clone));
        c->number_of_lines = number_of_lines;
        c->number_of_tokens = number_of_tokens;
        c->gapped = gapped;
        memcpy(c->id, id, 16);
        clone_add_file(c, file_a, line_a);
        clone_add_file(c, file_b, line_b);

        if (m->count == m->cap) {
            m->cap = m->cap ? m->cap * 2 : 64;
            m->clones = (code_clone **)realloc(m->clones, m->cap * sizeof(code_clone *));
        }
        m->clones[m->count] = c;
        cm_insert(m, id, m->count);
        m->count++;
    } else {
        c = m->clones[existing];
        clone_add_file(c, file_a, line_a);
        clone_add_file(c, file_b, line_b);
    }

    /* duplicated-lines accounting — mirrors CodeCloneMap::add, iterating the
     * NEW clone's DEDUPED file set (CodeClone dedups files by path:line, so a
     * self-clone where fileA==fileB is a single participant, not two). */
    const char *paths[2] = { file_a, file_b };
    int plines[2] = { line_a, line_b };
    int uniq = (strcmp(file_a, file_b) == 0 && line_a == line_b) ? 1 : 2;
    int new_count = 0, existing_count = 0;
    for (int k = 0; k < uniq; k++) {
        if (participant_seen_or_add(m, paths[k], plines[k])) {
            existing_count++;
        } else {
            new_count++;
        }
    }
    int extra = existing_count > 0 ? new_count : (new_count > 0 ? new_count - 1 : 0);
    m->number_of_duplicated_lines += (long)number_of_lines * extra;

    /* filesWithClones + largestCloneSize, over this add()'s two files */
    files_with_clones_add(m, file_a);
    files_with_clones_add(m, file_b);
    if (number_of_lines > m->largest_clone_size) {
        m->largest_clone_size = number_of_lines;
    }
}

size_t clone_map_num_gapped(const clone_map *m) {
    size_t n = 0;
    for (size_t i = 0; i < m->count; i++) {
        if (m->clones[i]->gapped) {
            n++;
        }
    }
    return n;
}

void clone_map_free(clone_map *m) {
    for (size_t i = 0; i < m->count; i++) {
        for (size_t j = 0; j < m->clones[i]->file_count; j++) {
            free(m->clones[i]->files[j].path);
        }
        free(m->clones[i]->files);
        free(m->clones[i]);
    }
    free(m->clones);
    free(m->slots);
    for (size_t i = 0; i < m->participant_count; i++) {
        free(m->participants[i].key);
    }
    free(m->participants);
    for (size_t i = 0; i < m->files_with_clones_count; i++) {
        free(m->files_with_clones[i]);
    }
    free(m->files_with_clones);
    memset(m, 0, sizeof *m);
}
