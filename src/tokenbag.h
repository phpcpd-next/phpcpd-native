#ifndef PHPCPD_TOKENBAG_H
#define PHPCPD_TOKENBAG_H

/*
 * Token-bag (SourcererCC-style) engine — native port of TokenBagStrategy +
 * BlockExtractor. Each function/method body becomes an order-invariant multiset
 * of tokens; two blocks are a clone when their token overlap reaches a
 * similarity threshold of the larger block. Detects REORDERED duplication that
 * the contiguous matchers (Rabin-Karp, suffix tree) miss.
 *
 * Accumulates blocks across all files, then compares once (postProcess).
 */

#include <stddef.h>
#include "signature.h"   /* normalize_mode */
#include "clone.h"

typedef struct tokenbag_builder tokenbag_builder;

tokenbag_builder *tbb_new(normalize_mode mode);
/* Extract function/method blocks; keep those with size >= min_tokens. */
void tbb_add_file(tokenbag_builder *b, const char *file, const char *src, size_t len,
                  int min_tokens);
void tbb_finish(tokenbag_builder *b, clone_map *map, double similarity);
void tbb_free(tokenbag_builder *b);

#endif /* PHPCPD_TOKENBAG_H */
