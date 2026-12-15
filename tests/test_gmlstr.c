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

static void check_length(const char *in, int want) {
    size_t n = 0;
    int rc = gml_utf8_length(in, &n);
    if ((want < 0 && rc == 0) || (want >= 0 && (rc || n != (size_t)want))) {
        printf("FAIL UTF-8 length (expected %d)\n", want);
        fails++;
    }
}

int main(void) {
    check("Hello World", "HELLO WORLD");
    check("", "");
    check("abcxyz", "ABCXYZ");
    check("a1-z_Z9 @[`{", "A1-Z_Z9 @[`{"); /* neighbours of a and z untouched */
    check("\xc3\xa9t\xc3\xa9", "\xc3\xa9T\xc3\xa9"); /* non-ASCII bytes unchanged */
    check_length("", 0);
    check_length("abc", 3);
    check_length("\xc3\xa9\xe6\xbc\xa2\xf0\x9f\x98\x80", 3);
    check_length("e\xcc\x81", 2); /* combining mark is another code point */
    check_length("\xe2\x82", -1); /* incomplete */
    check_length("\x80", -1); /* continuation without a lead */
    check_length("\xc0\xaf", -1); /* overlong */
    check_length("\xed\xa0\x80", -1); /* surrogate */
    check_length("\xf4\x90\x80\x80", -1); /* beyond U+10FFFF */
    if (fails) return 1;
    printf("gmlstr: 14 checks passed\n");
    return 0;
}
