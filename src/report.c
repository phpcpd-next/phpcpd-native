#include "report.h"

#include <stdlib.h>
#include <string.h>

static int clone_is_gapped(const code_clone *c) { return c->gapped; }

static const char *suggestion(const code_clone *c) {
    if (clone_is_gapped(c)) {
        return "Near-miss clone — consider parameterizing the diverging part or aligning both copies.";
    }
    for (size_t i = 0; i < c->file_count; i++) {
        if (strstr(c->files[i].path, "test") || strstr(c->files[i].path, "Test")) {
            return "Duplicate test scaffold — consider a shared base class or a @dataProvider.";
        }
    }
    if (c->number_of_lines >= 50) {
        return "Large block — extract into a method, class, or trait.";
    }
    return "Consider extracting the shared lines into a reusable method or constant.";
}

/* Print fileA's clone line range, each line prefixed with `indent` (verbose). */
static void print_source(FILE *out, const code_clone *c, const char *indent) {
    if (c->file_count == 0) {
        return;
    }
    const char *path = c->files[0].path;
    int start_line = c->files[0].line;
    int num_lines = c->number_of_lines;

    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return; }
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t got = buf ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (!buf) { return; }
    buf[got] = '\0';

    /* emit lines [start_line, start_line+num_lines), each indented, keeping
     * trailing newlines exactly as PHP file() + implode('') would. */
    int line = 1;
    size_t i = 0;
    while (line < start_line && i < got) {
        if (buf[i++] == '\n') line++;
    }
    int emitted = 0;
    while (emitted < num_lines && i < got) {
        fputs(indent, out);
        while (i < got) {
            char ch = buf[i++];
            fputc(ch, out);
            if (ch == '\n') break;
        }
        emitted++;
    }
    free(buf);
}

/* CodeCloneMapIterator order: stable-sort clones ascending by numberOfLines,
 * then array_reverse. Net total order: numberOfLines DESC, ties in reverse
 * insertion order (PHP 8 usort is stable). */
typedef struct { int lines; size_t idx; } order_ent;

static int order_cmp(const void *pa, const void *pb) {
    const order_ent *a = (const order_ent *)pa;
    const order_ent *b = (const order_ent *)pb;
    if (a->lines != b->lines) {
        return b->lines - a->lines;          /* larger first */
    }
    return (a->idx < b->idx) ? 1 : -1;       /* larger index first (reverse) */
}

/* Returns a malloc'd array of clone indices in CodeCloneMapIterator order.
 * Every reporter iterates `foreach ($clones as $clone)`, i.e. this order. */
static size_t *clone_order(const clone_map *m) {
    size_t n = m->count;
    order_ent *o = (order_ent *)malloc((n ? n : 1) * sizeof(order_ent));
    for (size_t i = 0; i < n; i++) { o[i].lines = m->clones[i]->number_of_lines; o[i].idx = i; }
    qsort(o, n, sizeof(order_ent), order_cmp);
    size_t *idx = (size_t *)malloc((n ? n : 1) * sizeof(size_t));
    for (size_t i = 0; i < n; i++) idx[i] = o[i].idx;
    free(o);
    return idx;
}

void report_text(FILE *out, const clone_map *m, int verbose) {
    size_t count = m->count;

    if (count > 0) {
        size_t gapped = clone_map_num_gapped(m);
        char note[64] = "";
        if (gapped > 0) {
            snprintf(note, sizeof note, " (%zu inconsistent)", gapped);
        }
        fprintf(out, "Found %zu code clones%s with %ld duplicated lines in %zu files:\n\n",
                count, note, m->number_of_duplicated_lines, m->files_with_clones_count);
    }

    size_t *order = count > 0 ? clone_order(m) : NULL;

    for (size_t oi = 0; oi < count; oi++) {
        const code_clone *c = m->clones[order[oi]];

        for (size_t fi = 0; fi < c->file_count; fi++) {
            int first = (fi == 0);
            const clone_file *file = &c->files[fi];
            int end = file->line + c->number_of_lines;

            if (first) {
                fprintf(out, "  - %s:%d-%d (%d lines)%s\n",
                        file->path, file->line, end, c->number_of_lines,
                        clone_is_gapped(c) ? " [inconsistent]" : "");
            } else {
                fprintf(out, "    %s:%d-%d\n", file->path, file->line, end);
            }
        }

        fprintf(out, "    \xe2\x86\x92 %s\n", suggestion(c));   /* '→' U+2192 */

        if (verbose) {
            fputc('\n', out);
            /* phpcpd quirk: CodeClone computes its id as md5(lines()) in the
             * constructor, memoizing $this->lines with the DEFAULT empty
             * indent; the later lines('    ') in verbose hits the memo and the
             * indent is ignored. So the effective prefix is empty. */
            print_source(out, c, "");
        }

        fputc('\n', out);
    }

    free(order);

    if (count == 0) {
        fprintf(out, "No code clones found.\n\n");
        return;
    }

    double percent = m->number_of_lines > 0
        ? ((double)m->number_of_duplicated_lines / m->number_of_lines) * 100.0
        : 0.0;
    long average = count > 0 ? (long)((double)m->number_of_duplicated_lines / (double)count) : 0;

    fprintf(out,
            "%.2f%% duplicated lines out of %d total lines of code.\n"
            "Average code clone size is %ld lines, the largest code clone has %d lines\n\n",
            percent, m->number_of_lines, average, m->largest_clone_size);
}

/* =========================================================================
 * Machine-readable reporters — byte-identical to Log\Json / Sarif / PMD.
 * ========================================================================= */

#define PHPCPD_VERSION "1.1.0"

static void percent_str(const clone_map *m, char *buf, size_t n) {
    double p = m->number_of_lines > 0
        ? ((double)m->number_of_duplicated_lines / m->number_of_lines) * 100.0 : 0.0;
    snprintf(buf, n, "%.2f%%", p);
}

/* Emit a JSON string (with quotes) exactly as PHP json_encode with
 * JSON_UNESCAPED_SLASHES: '/' stays literal, control chars -> \u00xx, and
 * non-ASCII (UTF-8) -> \uXXXX (surrogate pair beyond the BMP). */
static void json_str(FILE *out, const char *s, size_t len) {
    fputc('"', out);
    for (size_t i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"':  fputs("\\\"", out); i++; continue;
            case '\\': fputs("\\\\", out); i++; continue;
            case '\b': fputs("\\b", out);  i++; continue;
            case '\f': fputs("\\f", out);  i++; continue;
            case '\n': fputs("\\n", out);  i++; continue;
            case '\r': fputs("\\r", out);  i++; continue;
            case '\t': fputs("\\t", out);  i++; continue;
        }
        if (c < 0x20) { fprintf(out, "\\u%04x", c); i++; continue; }
        if (c < 0x80) { fputc((int)c, out); i++; continue; }
        /* UTF-8 -> code point -> \uXXXX */
        unsigned int cp; int extra;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { fprintf(out, "\\u%04x", c); i++; continue; }
        i++;
        for (int k = 0; k < extra && i < len; k++, i++) cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        if (cp <= 0xFFFF) {
            fprintf(out, "\\u%04x", cp);
        } else {
            cp -= 0x10000;
            fprintf(out, "\\u%04x\\u%04x", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
        }
    }
    fputc('"', out);
}

static void jind(FILE *out, int lvl) { for (int i = 0; i < lvl; i++) fputs("    ", out); }

void report_json(FILE *out, const clone_map *m) {
    char pct[32];
    percent_str(m, pct, sizeof pct);
    size_t *order = clone_order(m);
    size_t n = m->count;

    fputs("{\n", out);
    jind(out, 1); fputs("\"tool\": \"phpcpd-next\",\n", out);
    jind(out, 1); fputs("\"version\": \"" PHPCPD_VERSION "\",\n", out);
    jind(out, 1); fputs("\"summary\": {\n", out);
    jind(out, 2); fprintf(out, "\"clones\": %zu,\n", n);
    jind(out, 2); fprintf(out, "\"inconsistentClones\": %zu,\n", clone_map_num_gapped(m));
    jind(out, 2); fprintf(out, "\"duplicatedLines\": %ld,\n", m->number_of_duplicated_lines);
    jind(out, 2); fprintf(out, "\"filesWithClones\": %zu,\n", m->files_with_clones_count);
    jind(out, 2); fputs("\"percentage\": ", out); json_str(out, pct, strlen(pct)); fputc('\n', out);
    jind(out, 1); fputs("},\n", out);

    if (n == 0) {
        jind(out, 1); fputs("\"clones\": []\n", out);
    } else {
        jind(out, 1); fputs("\"clones\": [\n", out);
        for (size_t oi = 0; oi < n; oi++) {
            const code_clone *c = m->clones[order[oi]];
            jind(out, 2); fputs("{\n", out);
            jind(out, 3); fprintf(out, "\"lines\": %d,\n", c->number_of_lines);
            jind(out, 3); fprintf(out, "\"tokens\": %d,\n", c->number_of_tokens);
            jind(out, 3); fprintf(out, "\"gapped\": %s,\n", c->gapped ? "true" : "false");
            jind(out, 3); fputs("\"files\": [\n", out);
            for (size_t fi = 0; fi < c->file_count; fi++) {
                jind(out, 4); fputs("{\n", out);
                jind(out, 5); fputs("\"path\": ", out); json_str(out, c->files[fi].path, strlen(c->files[fi].path)); fputs(",\n", out);
                jind(out, 5); fprintf(out, "\"line\": %d\n", c->files[fi].line);
                jind(out, 4); fputs(fi + 1 < c->file_count ? "},\n" : "}\n", out);
            }
            jind(out, 3); fputs("]\n", out);
            jind(out, 2); fputs(oi + 1 < n ? "},\n" : "}\n", out);
        }
        jind(out, 1); fputs("]\n", out);
    }
    fputs("}\n", out);
    free(order);
}

void report_sarif(FILE *out, const clone_map *m) {
    size_t *order = clone_order(m);
    size_t n = m->count;

    fputs("{\n", out);
    jind(out, 1); fputs("\"$schema\": \"https://json.schemastore.org/sarif-2.1.0.json\",\n", out);
    jind(out, 1); fputs("\"version\": \"2.1.0\",\n", out);
    jind(out, 1); fputs("\"runs\": [\n", out);
    jind(out, 2); fputs("{\n", out);
    jind(out, 3); fputs("\"tool\": {\n", out);
    jind(out, 4); fputs("\"driver\": {\n", out);
    jind(out, 5); fputs("\"name\": \"phpcpd-next\",\n", out);
    jind(out, 5); fputs("\"informationUri\": \"https://github.com/phpcpd-next/phpcpd\",\n", out);
    jind(out, 5); fputs("\"version\": \"" PHPCPD_VERSION "\",\n", out);
    jind(out, 5); fputs("\"rules\": [\n", out);
    jind(out, 6); fputs("{\n", out);
    jind(out, 7); fputs("\"id\": \"duplicate-code\",\n", out);
    jind(out, 7); fputs("\"name\": \"DuplicateCode\",\n", out);
    jind(out, 7); fputs("\"shortDescription\": {\n", out);
    jind(out, 8); fputs("\"text\": \"Exact duplicated code (Type-1/2).\"\n", out);
    jind(out, 7); fputs("}\n", out);
    jind(out, 6); fputs("},\n", out);
    jind(out, 6); fputs("{\n", out);
    jind(out, 7); fputs("\"id\": \"inconsistent-clone\",\n", out);
    jind(out, 7); fputs("\"name\": \"InconsistentClone\",\n", out);
    jind(out, 7); fputs("\"shortDescription\": {\n", out);
    jind(out, 8); fputs("\"text\": ", out);
    {
        const char *desc = "Gapped (Type-3) clone \xe2\x80\x94 copies diverge; bug risk.";
        json_str(out, desc, strlen(desc));
    }
    fputc('\n', out);
    jind(out, 7); fputs("}\n", out);
    jind(out, 6); fputs("}\n", out);
    jind(out, 5); fputs("]\n", out);
    jind(out, 4); fputs("}\n", out);
    jind(out, 3); fputs("},\n", out);

    if (n == 0) {
        jind(out, 3); fputs("\"results\": []\n", out);
    } else {
        jind(out, 3); fputs("\"results\": [\n", out);
        for (size_t oi = 0; oi < n; oi++) {
            const code_clone *c = m->clones[order[oi]];
            char msg[256];
            snprintf(msg, sizeof msg,
                     "%s clone: %d lines, %d tokens duplicated across %zu locations.",
                     c->gapped ? "Inconsistent (gapped)" : "Exact",
                     c->number_of_lines, c->number_of_tokens, c->file_count);
            jind(out, 4); fputs("{\n", out);
            jind(out, 5); fprintf(out, "\"ruleId\": \"%s\",\n", c->gapped ? "inconsistent-clone" : "duplicate-code");
            jind(out, 5); fprintf(out, "\"level\": \"%s\",\n", c->gapped ? "warning" : "note");
            jind(out, 5); fputs("\"message\": {\n", out);
            jind(out, 6); fputs("\"text\": ", out); json_str(out, msg, strlen(msg)); fputc('\n', out);
            jind(out, 5); fputs("},\n", out);
            jind(out, 5); fputs("\"locations\": [\n", out);
            for (size_t fi = 0; fi < c->file_count; fi++) {
                jind(out, 6); fputs("{\n", out);
                jind(out, 7); fputs("\"physicalLocation\": {\n", out);
                jind(out, 8); fputs("\"artifactLocation\": {\n", out);
                jind(out, 9); fputs("\"uri\": ", out); json_str(out, c->files[fi].path, strlen(c->files[fi].path)); fputc('\n', out);
                jind(out, 8); fputs("},\n", out);
                jind(out, 8); fputs("\"region\": {\n", out);
                jind(out, 9); fprintf(out, "\"startLine\": %d\n", c->files[fi].line);
                jind(out, 8); fputs("}\n", out);
                jind(out, 7); fputs("}\n", out);
                jind(out, 6); fputs(fi + 1 < c->file_count ? "},\n" : "}\n", out);
            }
            jind(out, 5); fputs("]\n", out);
            jind(out, 4); fputs(oi + 1 < n ? "},\n" : "}\n", out);
        }
        jind(out, 3); fputs("]\n", out);
    }
    jind(out, 2); fputs("}\n", out);
    jind(out, 1); fputs("]\n", out);
    fputs("}\n", out);
    free(order);
}

/* XML attribute value escaping (DOMDocument setAttribute serialization). */
static void xml_attr(FILE *out, const char *s) {
    for (const char *p = s; *p; p++) {
        switch (*p) {
            case '&': fputs("&amp;", out); break;
            case '<': fputs("&lt;", out); break;
            case '>': fputs("&gt;", out); break;
            case '"': fputs("&quot;", out); break;
            default:  fputc(*p, out);
        }
    }
}

/* Emit fileA's clone line range as an XML text node body (createTextNode
 * serialization: escape & < >), verbatim otherwise — this is $clone->lines(). */
static void codefragment(FILE *out, const code_clone *c) {
    if (c->file_count == 0) return;
    FILE *f = fopen(c->files[0].path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return; }
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t got = buf ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (!buf) return;
    buf[got] = '\0';

    int line = 1; size_t i = 0;
    while (line < c->files[0].line && i < got) if (buf[i++] == '\n') line++;
    int emitted = 0;
    while (emitted < c->number_of_lines && i < got) {
        while (i < got) {
            char ch = buf[i++];
            switch (ch) {
                case '&': fputs("&amp;", out); break;
                case '<': fputs("&lt;", out); break;
                case '>': fputs("&gt;", out); break;
                default:  fputc(ch, out);
            }
            if (ch == '\n') break;
        }
        emitted++;
    }
    free(buf);
}

void report_pmd(FILE *out, const clone_map *m) {
    size_t *order = clone_order(m);
    size_t n = m->count;

    fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", out);
    if (n == 0) {
        fputs("<pmd-cpd/>\n", out);
        free(order);
        return;
    }
    fputs("<pmd-cpd>\n", out);
    for (size_t oi = 0; oi < n; oi++) {
        const code_clone *c = m->clones[order[oi]];
        fprintf(out, "  <duplication lines=\"%d\" tokens=\"%d\">\n",
                c->number_of_lines, c->number_of_tokens);
        for (size_t fi = 0; fi < c->file_count; fi++) {
            fputs("    <file path=\"", out);
            xml_attr(out, c->files[fi].path);
            fprintf(out, "\" line=\"%d\"/>\n", c->files[fi].line);
        }
        fputs("    <codefragment>", out);
        codefragment(out, c);
        fputs("</codefragment>\n", out);
        fputs("  </duplication>\n", out);
    }
    fputs("</pmd-cpd>\n", out);
    free(order);
}
