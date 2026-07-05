#ifndef PHPCPD_FINDER_H
#define PHPCPD_FINDER_H

/*
 * File discovery — native port of Util\FileFinder. Recursively walks the given
 * directories, keeping files whose name ends in one of `suffixes` (empty = all)
 * and skipping paths matched by `excludes` (glob via fnmatch, or plain
 * substring); excluded directories are pruned during the walk. The result is
 * deduplicated and sorted (byte order, matching PHP's sort()).
 */

#include <stddef.h>

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} file_list;

void file_list_free(file_list *fl);

file_list find_files(const char *const *dirs, size_t ndirs,
                     const char *const *suffixes, size_t nsuf,
                     const char *const *excludes, size_t nexc);

#endif /* PHPCPD_FINDER_H */
