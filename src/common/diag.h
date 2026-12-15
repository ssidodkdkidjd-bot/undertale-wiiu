/* Startup diagnostic: walk an archive through the startup pipeline one
   stage at a time and report the first unsupported operation clearly,
   instead of stalling. Stages: open, link, room, placements, create,
   frames. Lines are aggregates and mechanics only: no strings, names or
   content strings from the archive (failure codes carry fixed labels). Local diagnostic
   output is never uploaded anywhere by this code. */
#ifndef GML_DIAG_H
#define GML_DIAG_H

#include <stddef.h>
#include <stdint.h>

#define DIAG_MAX_LINES 14
#define DIAG_LINE_MAX 160
#define DIAG_MAX_INSTANCES 64
#define DIAG_FRAMES 60
#define DIAG_ARCHIVE_MAX_BYTES (256u * 1024u * 1024u)

typedef struct {
    int stop_stage; /* 0..5, or -1 when the walk completed */
    int nlines;
    char lines[DIAG_MAX_LINES][DIAG_LINE_MAX];
} DiagReport;

/* Always returns 0; the report carries the outcome. */
int diag_run(const void *data, size_t size, DiagReport *out);

/* The caller opens, sizes and closes one handle. Read the advertised
   length into an aligned allocation only after the size check succeeds.
   The caller owns the returned buffer, and can release it with release. */
typedef enum {
    DIAG_INPUT_OK, DIAG_INPUT_SIZE, DIAG_INPUT_LIMIT,
    DIAG_INPUT_ALLOC, DIAG_INPUT_READ
} DiagInputStatus;
DiagInputStatus diag_read_input(int32_t handle, uint32_t size, void **out,
                               void *(*allocate)(size_t, size_t),
                               void (*release)(void *),
                               uint32_t (*read_data)(int32_t, void *, uint32_t, uint32_t));

#endif
