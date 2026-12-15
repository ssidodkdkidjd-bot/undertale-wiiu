#include "../src/common/diag.h"
#include <assert.h>
#include <stdio.h>

static unsigned allocations, reads, releases;
static uint32_t length;
static uint32_t returned;
static char held;
static int fail_alloc;

static void *fake_alloc(size_t alignment, size_t padded) {
    ++allocations;
    assert(alignment == 64 && padded == ((length + 63u) & ~63u));
    return fail_alloc ? NULL : &held;
}
static void fake_free(void *p) { assert(p == &held); ++releases; }
static uint32_t fake_read(int32_t handle, void *p, uint32_t unit, uint32_t count) {
    assert(handle == 5 && p == &held && unit == 1 && count == length);
    ++reads;
    return returned;
}
static void check(uint32_t len, uint32_t nread, int oom, DiagInputStatus want,
                  unsigned a, unsigned r, unsigned f) {
    length = len;
    returned = nread;
    fail_alloc = oom;
    allocations = reads = releases = 0;
    void *p = &held;
    DiagInputStatus status = diag_read_input(5, len, &p, fake_alloc, fake_free, fake_read);
    assert(status == want && p == (want == DIAG_INPUT_OK ? &held : NULL));
    assert(allocations == a && reads == r && releases == f);
}
int main(void) {
    check(0, 0, 0, DIAG_INPUT_SIZE, 0, 0, 0);
    check(DIAG_ARCHIVE_MAX_BYTES + 1, 0, 0, DIAG_INPUT_LIMIT, 0, 0, 0);
    check(UINT32_MAX, 0, 0, DIAG_INPUT_LIMIT, 0, 0, 0);
    check(DIAG_ARCHIVE_MAX_BYTES, 0, 1, DIAG_INPUT_ALLOC, 1, 0, 0);
    check(127, 0, 0, DIAG_INPUT_READ, 1, 1, 1);
    check(127, 126, 0, DIAG_INPUT_READ, 1, 1, 1);
    check(127, 127, 0, DIAG_INPUT_OK, 1, 1, 0);
    puts("bounded diagnostic reader: 7 cases passed");
    return 0;
}
