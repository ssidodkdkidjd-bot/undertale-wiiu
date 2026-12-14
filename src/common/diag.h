/* Startup diagnostic: walk an archive through the startup pipeline one
   stage at a time and report the first unsupported operation clearly,
   instead of stalling. Stages: open, link, room, placements, create,
   frames. Lines are aggregates and mechanics only: no strings, names or
   content from the archive (error text is sanitized). Local diagnostic
   output is never uploaded anywhere by this code. */
#ifndef GML_DIAG_H
#define GML_DIAG_H

#include <stddef.h>

#define DIAG_MAX_LINES 14
#define DIAG_LINE_MAX 120
#define DIAG_MAX_INSTANCES 64
#define DIAG_FRAMES 60

typedef struct {
    int stop_stage; /* 0..5, or -1 when the walk completed */
    int nlines;
    char lines[DIAG_MAX_LINES][DIAG_LINE_MAX];
} DiagReport;

/* Always returns 0; the report carries the outcome. */
int diag_run(const void *data, size_t size, DiagReport *out);

#endif
