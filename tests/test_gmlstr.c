#include <stdio.h>
#include <string.h>
#include "../src/common/gmlstr.h"

static int fails;
static void check(const char *in, const char *want) {
    char buf[64];
    strcpy(buf, in);
    gml_ascii_upper(buf);
    if (strcmp(buf, want)) { printf("FAIL upper %s -> %s\n", in, buf); fails++; }
}

int main(void) {
    check("Hello World", "HELLO WORLD");
    check("", "");
    check("abcxyz", "ABCXYZ");
    check("a1-z_Z9 @[`{", "A1-Z_Z9 @[`{"); /* neighbours of a and z untouched */
    check("\xc3\xa9t\xc3\xa9", "\xc3\xa9T\xc3\xa9"); /* non-ASCII bytes unchanged */
    if (fails) return 1;
    printf("gmlstr: 5 checks passed\n");
    return 0;
}
