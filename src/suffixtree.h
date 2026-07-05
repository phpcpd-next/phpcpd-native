#ifndef PHPCPD_SUFFIXTREE_H
#define PHPCPD_SUFFIXTREE_H

/*
 * Suffix-tree (ConQAT approximate-clone) engine — native port of
 * SuffixTreeStrategy + ApproximateCloneDetectingSuffixTree. Detects Type-3
 * (gapped / inconsistent) clones via an edit-distance-bounded suffix-tree walk.
 *
 * Unlike Rabin-Karp (per-file scan), this accumulates ALL files into one word,
 * appends a single sentinel, then runs once.
 */

#include <stddef.h>
#include "signature.h"   /* normalize_mode */
#include "clone.h"

typedef struct suffixtree_builder suffixtree_builder;

suffixtree_builder *stb_new(normalize_mode mode);
void stb_add_file(suffixtree_builder *b, const char *file, const char *src, size_t len);
void stb_finish(suffixtree_builder *b, clone_map *map,
                int min_tokens, int min_lines, int edit_distance, int head_equality);
void stb_free(suffixtree_builder *b);

#endif /* PHPCPD_SUFFIXTREE_H */
