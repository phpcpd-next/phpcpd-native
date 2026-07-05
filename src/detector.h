#ifndef PHPCPD_DETECTOR_H
#define PHPCPD_DETECTOR_H

/*
 * Rabin-Karp clone detector — native port of DefaultStrategy::scan().
 *
 * A window-hash table (persisting across files, as phpcpd's $hashes does)
 * remembers the first occurrence of each min-tokens window; a later match
 * records a clone against it. Feed files in a fixed order: the first file a
 * window is seen in becomes side A of any clone.
 */

#include "signature.h"
#include "clone.h"

typedef struct detector detector;

detector *detector_new(void);
void      detector_free(detector *d);

/* Tokenize+scan one file into the map. `file` must stay valid for the run
 * (its pointer is stored in the window table as the first-occurrence site). */
void detector_process_file(detector *d, const char *file,
                           const filetokens *ft, clone_map *map,
                           int min_tokens, int min_lines);

#endif /* PHPCPD_DETECTOR_H */
