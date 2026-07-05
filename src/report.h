#ifndef PHPCPD_REPORT_H
#define PHPCPD_REPORT_H

/* Clone reporters — native ports of Log\Text / Json / Sarif / PMD, each
 * byte-identical to phpcpd's output (verified by the report differential). */

#include <stdio.h>
#include "clone.h"

void report_text(FILE *out, const clone_map *m, int verbose);
void report_json(FILE *out, const clone_map *m);   /* Log\Json  (json_encode) */
void report_sarif(FILE *out, const clone_map *m);  /* Log\Sarif (SARIF 2.1.0) */
void report_pmd(FILE *out, const clone_map *m);     /* Log\PMD   (DOMDocument) */

#endif /* PHPCPD_REPORT_H */
