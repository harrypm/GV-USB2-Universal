/* DBG: storage for the callback records, written at exit to GVUSB2_DBG_CSV */
#include <stdio.h>
#include <stdlib.h>
#include "internal.h"
dbg_rec *dbg_recs; volatile long dbg_n; long dbg_cap;
static void dbg_write(void)
{
    const char *p = getenv("GVUSB2_DBG_CSV");
    FILE *f = p ? fopen(p, "w") : NULL;
    long n = dbg_n < dbg_cap ? dbg_n : dbg_cap;
    if (!f || !n) return;
    int64_t t0 = dbg_recs[0].t0;
    for (long k = 0; k < n; k++) { dbg_rec *q = &dbg_recs[k]; fprintf(f, "%d,%lld,%lld,%lld,%d,%d,%d,%d\n", q->kind, (long long)(q->t0 - t0), (long long)(q->t1 - q->t0), (long long)(q->t2 - q->t0), q->bytes, q->zero, q->bad, q->status); }
    fclose(f);
}
__attribute__((constructor)) static void dbg_init(void)
{
    dbg_cap = 700L * 300; dbg_recs = calloc((size_t)dbg_cap, sizeof *dbg_recs); atexit(dbg_write);
}