#ifndef PHPCPD_CLONE_H
#define PHPCPD_CLONE_H

/*
 * The clone model — native port of CodeClone / CodeCloneFile / CodeCloneMap.
 *
 * A CodeClone's identity is the md5 of its source text (the line range in its
 * first file), exactly as phpcpd computes it. CodeCloneMap dedups by that id
 * and merges file participants, so a block duplicated across 3+ files collapses
 * into one multi-file clone — matching phpcpd's output.
 */

#include <stddef.h>

typedef struct {
    char *path;
    int   line;
} clone_file;

typedef struct {
    clone_file *files;        /* participants, deduped by path:line, in order */
    size_t      file_count;
    size_t      file_cap;
    int         number_of_lines;
    int         number_of_tokens;
    int         gapped;       /* Type-3 / inconsistent (suffix-tree only)      */
    unsigned char id[16];     /* md5 of the clone's source text (fileA range)  */
} code_clone;

typedef struct {
    code_clone **clones;      /* insertion order, post-dedup                   */
    size_t       count;
    size_t       cap;

    /* id -> clone index, open-addressed, for dedup/merge on add */
    struct cm_slot *slots;
    size_t          slot_cap;

    /* participant / line accounting, mirrors CodeCloneMap::add */
    struct pc_slot *participants;
    size_t          participant_cap;
    size_t          participant_count;

    /* distinct file names that participate in any clone (filesWithClones) */
    char  **files_with_clones;
    size_t  files_with_clones_count;
    size_t  files_with_clones_cap;

    int  number_of_lines;
    long number_of_duplicated_lines;
    int  largest_clone_size;
} clone_map;

void clone_map_init(clone_map *m);
void clone_map_free(clone_map *m);
void clone_map_add_to_lines(clone_map *m, int n);

/* Add a clone (fileA first, then fileB). Reads fileA's source to compute the
 * content id, then dedup-merges into the map, mirroring CodeCloneMap::add. */
void clone_map_add(clone_map *m,
                   const char *file_a, int line_a,
                   const char *file_b, int line_b,
                   int number_of_lines, int number_of_tokens, int gapped);

/* Count of clones (post-merge) flagged gapped — CodeCloneMap::numberOfGappedClones. */
size_t clone_map_num_gapped(const clone_map *m);

#endif /* PHPCPD_CLONE_H */
