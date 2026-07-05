#include "finder.h"

#include <dirent.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int str_ends_with(const char *s, const char *suffix) {
    size_t ls = strlen(s), lp = strlen(suffix);
    return ls >= lp && memcmp(s + ls - lp, suffix, lp) == 0;
}

static int has_suffix(const char *path, const char *const *suffixes, size_t nsuf) {
    if (nsuf == 0) return 1;
    for (size_t i = 0; i < nsuf; i++) {
        if (str_ends_with(path, suffixes[i])) return 1;
    }
    return 0;
}

static int is_glob(const char *pat) {
    return strpbrk(pat, "*?[") != NULL;
}

/* FileFinder::isExcluded — glob (fnmatch on path or name) or plain substring. */
static int is_excluded(const char *path, const char *name,
                       const char *const *excludes, size_t nexc) {
    for (size_t i = 0; i < nexc; i++) {
        const char *ex = excludes[i];
        if (is_glob(ex)) {
            if (fnmatch(ex, path, 0) == 0 || fnmatch(ex, name, 0) == 0) return 1;
        } else if (strstr(path, ex) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void fl_push(file_list *fl, const char *path) {
    if (fl->count == fl->cap) {
        fl->cap = fl->cap ? fl->cap * 2 : 256;
        fl->items = (char **)realloc(fl->items, fl->cap * sizeof(char *));
    }
    fl->items[fl->count++] = strdup(path);
}

static void walk(const char *dir, const char *const *suffixes, size_t nsuf,
                 const char *const *excludes, size_t nexc, file_list *out) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;

        size_t plen = strlen(dir) + 1 + strlen(name) + 1;
        char *path = (char *)malloc(plen);
        snprintf(path, plen, "%s/%s", dir, name);

        struct stat st;
        if (stat(path, &st) != 0) { free(path); continue; }

        if (S_ISDIR(st.st_mode)) {
            /* prune: don't descend into excluded directories */
            if (!is_excluded(path, name, excludes, nexc)) {
                walk(path, suffixes, nsuf, excludes, nexc, out);
            }
        } else if (S_ISREG(st.st_mode)) {
            if (has_suffix(path, suffixes, nsuf) &&
                !is_excluded(path, name, excludes, nexc)) {
                fl_push(out, path);
            }
        }
        free(path);
    }
    closedir(d);
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

file_list find_files(const char *const *dirs, size_t ndirs,
                     const char *const *suffixes, size_t nsuf,
                     const char *const *excludes, size_t nexc) {
    file_list fl = {0};
    for (size_t i = 0; i < ndirs; i++) {
        struct stat st;
        if (stat(dirs[i], &st) == 0 && S_ISDIR(st.st_mode)) {   /* FileFinder: is_dir */
            walk(dirs[i], suffixes, nsuf, excludes, nexc, &fl);
        }
    }
    /* sort (byte order == PHP sort() on non-numeric strings), then dedup */
    qsort(fl.items, fl.count, sizeof(char *), cmp_str);
    size_t w = 0;
    for (size_t r = 0; r < fl.count; r++) {
        if (w == 0 || strcmp(fl.items[w - 1], fl.items[r]) != 0) {
            fl.items[w++] = fl.items[r];
        } else {
            free(fl.items[r]);
        }
    }
    fl.count = w;
    return fl;
}

void file_list_free(file_list *fl) {
    for (size_t i = 0; i < fl->count; i++) free(fl->items[i]);
    free(fl->items);
    fl->items = NULL;
    fl->count = fl->cap = 0;
}
