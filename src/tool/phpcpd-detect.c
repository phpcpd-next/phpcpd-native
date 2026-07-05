/*
 * phpcpd-detect — native Rabin-Karp clone detection over a list of files.
 *
 * Dumps clones as newline-delimited JSON (one object per merged clone),
 * byte-compatible with bin/dump-clones.php (which drives the real phpcpd
 * DefaultStrategy). Files are processed in the order given, so the first file
 * a window appears in is side A — pass the same order to both sides.
 *
 * Usage: phpcpd-detect [--min-tokens N] [--min-lines M]
 *                      [--fuzzy|--type-anchored] <file.php>...
 */
#include "signature.h"
#include "detector.h"
#include "suffixtree.h"
#include "tokenbag.h"
#include "finder.h"
#include "clone.h"
#include "report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Default per-file byte ceiling. Hand-written PHP source practically never
 * exceeds this; files above it are generated/minified/data blobs, which are not
 * meaningful DRY targets AND are what make a low-threshold exact-matcher run
 * blow up super-linearly (window count grows with tokens; self-matches inside
 * one huge file drive an O(matches^2) merge). Override with --max-file-size;
 * pass 0 to disable the limit entirely. */
#define DEFAULT_MAX_FILE_SIZE (1024L * 1024L)   /* 1 MiB */

/* Parse a human-friendly size: a number with an optional K/M/G suffix (binary,
 * i.e. KiB/MiB/GiB). "0" (or a non-positive value) disables the limit. */
static long parse_size(const char *s) {
    char *end;
    double v = strtod(s, &end);
    long mult = 1;
    if (*end == 'k' || *end == 'K') mult = 1024L;
    else if (*end == 'm' || *end == 'M') mult = 1024L * 1024L;
    else if (*end == 'g' || *end == 'G') mult = 1024L * 1024L * 1024L;
    return (long)(v * (double)mult);
}

/* If `max > 0` and `path` is larger than it, print a skip notice to stderr (so
 * the user knows the file was left out of the scan) and return 1. */
static int too_big(const char *path, long max) {
    if (max <= 0) return 0;
    struct stat st;
    if (stat(path, &st) == 0 && (long)st.st_size > max) {
        fprintf(stderr,
                "phpcpd-detect: skipping %s (%ld bytes exceeds --max-file-size %ld)\n",
                path, (long)st.st_size, max);
        return 1;
    }
    return 0;
}

static char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static void print_json_string(FILE *out, const char *s) {
    fputc('"', out);
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        switch (c) {
            case '"':  fputs("\\\"", out); break;
            case '\\': fputs("\\\\", out); break;
            default:
                if (c < 0x20) fprintf(out, "\\u%04x", c); else fputc(c, out);
        }
    }
    fputc('"', out);
}

enum out_fmt { FMT_NDJSON, FMT_TEXT, FMT_JSON, FMT_SARIF, FMT_PMD };

/* Write a report in the given format to `out` (stdout or a --log-* file). */
static void emit(FILE *out, enum out_fmt fmt, const clone_map *map, int verbose) {
    switch (fmt) {
        case FMT_TEXT:  report_text(out, map, verbose); break;
        case FMT_JSON:  report_json(out, map); break;
        case FMT_SARIF: report_sarif(out, map); break;
        case FMT_PMD:   report_pmd(out, map); break;
        case FMT_NDJSON: default:
            /* debug dump used by the clone/suffixtree/tokenbag differentials */
            fprintf(out, "{\"clones\":%zu,\"duplicatedLines\":%ld,\"lines\":%d}\n",
                    map->count, map->number_of_duplicated_lines, map->number_of_lines);
            for (size_t i = 0; i < map->count; i++) {
                const code_clone *c = map->clones[i];
                fputs("{\"files\":[", out);
                for (size_t j = 0; j < c->file_count; j++) {
                    if (j) fputc(',', out);
                    fputs("{\"path\":", out);
                    print_json_string(out, c->files[j].path);
                    fprintf(out, ",\"line\":%d}", c->files[j].line);
                }
                fprintf(out, "],\"lines\":%d,\"tokens\":%d}\n",
                        c->number_of_lines, c->number_of_tokens);
            }
            break;
    }
}

/* Write `fmt` to `path`, or report an error. */
static void emit_to_file(const char *path, enum out_fmt fmt, const clone_map *map) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
    emit(f, fmt, map, 0);
    fclose(f);
}

int main(int argc, char **argv) {
    int min_tokens = 70, min_lines = 5;
    long max_file_size = DEFAULT_MAX_FILE_SIZE;
    int edit_distance = 0, head_equality = 0;
    double similarity = 0.7;
    int suffixtree = 0, tokenbag = 0;
    normalize_mode mode = NORMALIZE_NONE;
    enum out_fmt fmt = FMT_NDJSON;
    int verbose = 0, list_files = 0;
    const char *log_json = NULL, *log_sarif = NULL, *log_pmd = NULL;

    const char **pos = (const char **)calloc((size_t)argc, sizeof(char *));
    int npos = 0;
    /* suffixes seeded with ".php" (as phpcpd's ArgumentsBuilder does); --suffix
     * appends. excludes start empty; --exclude appends. */
    const char **suffixes = (const char **)calloc((size_t)argc + 1, sizeof(char *));
    int nsuf = 0;
    suffixes[nsuf++] = ".php";
    const char **excludes = (const char **)calloc((size_t)argc + 1, sizeof(char *));
    int nexc = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--min-tokens") == 0 && i + 1 < argc) {
            min_tokens = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--min-lines") == 0 && i + 1 < argc) {
            min_lines = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--max-file-size") == 0 && i + 1 < argc) {
            max_file_size = parse_size(argv[++i]);
        } else if (strcmp(argv[i], "--edit-distance") == 0 && i + 1 < argc) {
            edit_distance = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--head-equality") == 0 && i + 1 < argc) {
            head_equality = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--min-similarity") == 0 && i + 1 < argc) {
            similarity = atof(argv[++i]);
        } else if (strcmp(argv[i], "--suffix") == 0 && i + 1 < argc) {
            suffixes[nsuf++] = argv[++i];
        } else if (strcmp(argv[i], "--exclude") == 0 && i + 1 < argc) {
            excludes[nexc++] = argv[++i];
        } else if (strcmp(argv[i], "--list-files") == 0) {
            list_files = 1;
        } else if (strcmp(argv[i], "--algorithm") == 0 && i + 1 < argc) {
            const char *a = argv[++i];
            suffixtree = (strcmp(a, "suffixtree") == 0);
            tokenbag = (strcmp(a, "tokenbag") == 0);
        } else if (strcmp(argv[i], "--fuzzy") == 0) {
            mode = NORMALIZE_FUZZY;
        } else if (strcmp(argv[i], "--type-anchored") == 0) {
            mode = NORMALIZE_TYPE_ANCHORED;
        } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            const char *f = argv[++i];
            if (strcmp(f, "text") == 0)       fmt = FMT_TEXT;
            else if (strcmp(f, "json") == 0)  fmt = FMT_JSON;
            else if (strcmp(f, "sarif") == 0) fmt = FMT_SARIF;
            else if (strcmp(f, "pmd") == 0)   fmt = FMT_PMD;
            else                              fmt = FMT_NDJSON;
        } else if (strcmp(argv[i], "--log-json") == 0 && i + 1 < argc) {
            log_json = argv[++i];
        } else if (strcmp(argv[i], "--log-sarif") == 0 && i + 1 < argc) {
            log_sarif = argv[++i];
        } else if (strcmp(argv[i], "--log-pmd") == 0 && i + 1 < argc) {
            log_pmd = argv[++i];
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
        } else {
            pos[npos++] = argv[i];
        }
    }
    if (npos == 0) {
        fprintf(stderr, "usage: %s [options] <file-or-directory>...\n"
                        "  --algorithm rabin-karp|suffixtree|tokenbag  --min-tokens N  --min-lines M\n"
                        "  --edit-distance E  --head-equality H  --min-similarity S\n"
                        "  --max-file-size SIZE  (default 1M; K/M/G suffix; 0 disables)\n"
                        "  --fuzzy|--type-anchored  --suffix .ext  --exclude PATTERN\n"
                        "  --format text|ndjson  --verbose  --list-files\n", argv[0]);
        return 1;
    }

    /* Resolve the scan list. If any positional arg is a directory, run in
     * "finder mode" (walk the directories like phpcpd's FileFinder: apply
     * suffix/exclude, dedup, sort). Otherwise treat the args as an explicit,
     * order-preserving file list. */
    int finder_mode = 0;
    for (int i = 0; i < npos; i++) {
        struct stat st;
        if (stat(pos[i], &st) == 0 && S_ISDIR(st.st_mode)) { finder_mode = 1; break; }
    }

    const char **files;
    int nfiles;
    file_list resolved = {0};
    if (finder_mode) {
        resolved = find_files(pos, (size_t)npos, suffixes, (size_t)nsuf,
                              excludes, (size_t)nexc);
        files = (const char **)resolved.items;
        nfiles = (int)resolved.count;
    } else {
        files = pos;
        nfiles = npos;
    }

    if (list_files) {
        for (int i = 0; i < nfiles; i++) printf("%s\n", files[i]);
        file_list_free(&resolved);
        free(pos); free(suffixes); free(excludes);
        return 0;
    }

    clone_map map;
    clone_map_init(&map);

    if (tokenbag) {
        tokenbag_builder *b = tbb_new(mode);
        for (int i = 0; i < nfiles; i++) {
            if (too_big(files[i], max_file_size)) continue;
            size_t len;
            char *buf = read_file(files[i], &len);
            if (!buf) { fprintf(stderr, "cannot read %s\n", files[i]); continue; }
            tbb_add_file(b, files[i], buf, len, min_tokens);
            free(buf);
        }
        tbb_finish(b, &map, similarity);
        tbb_free(b);
    } else if (suffixtree) {
        suffixtree_builder *b = stb_new(mode);
        for (int i = 0; i < nfiles; i++) {
            if (too_big(files[i], max_file_size)) continue;
            size_t len;
            char *buf = read_file(files[i], &len);
            if (!buf) { fprintf(stderr, "cannot read %s\n", files[i]); continue; }
            stb_add_file(b, files[i], buf, len);
            free(buf);
        }
        stb_finish(b, &map, min_tokens, min_lines, edit_distance, head_equality);
        stb_free(b);
    } else {
        detector *d = detector_new();
        for (int i = 0; i < nfiles; i++) {
            if (too_big(files[i], max_file_size)) continue;
            size_t len;
            char *buf = read_file(files[i], &len);
            if (!buf) { fprintf(stderr, "cannot read %s\n", files[i]); continue; }
            filetokens *ft = filetokens_build(buf, len, mode);
            free(buf);
            if (!ft) continue;
            detector_process_file(d, files[i], ft, &map, min_tokens, min_lines);
            filetokens_free(ft);
        }
        detector_free(d);
    }

    emit(stdout, fmt, &map, verbose);

    /* --log-* : write report files (in addition to stdout), like phpcpd. */
    if (log_json)  emit_to_file(log_json,  FMT_JSON,  &map);
    if (log_sarif) emit_to_file(log_sarif, FMT_SARIF, &map);
    if (log_pmd)   emit_to_file(log_pmd,   FMT_PMD,   &map);

    /* CI gate: exit 1 when clones were found, 0 otherwise (as phpcpd does). */
    int exit_code = map.count > 0 ? 1 : 0;

    clone_map_free(&map);
    file_list_free(&resolved);
    free(pos); free(suffixes); free(excludes);
    return exit_code;
}
