#include <stdio.h>
#include "../src/common/gmlrand.h"

int main(void) {
    uint64_t st = 12345; /* fixed seed: the checks are deterministic */
    int lo5 = 0, hi5 = 0, lo24 = 0, hi24 = 0, bad = 0;
    for (int i = 0; i < 20000; i++) {
        int64_t v = gml_rng_irandom(&st, 5);
        if (v < 0 || v > 5) bad = 1;
        if (v == 0) lo5 = 1;
        if (v == 5) hi5 = 1;
        int64_t r = gml_rng_irandom_range(&st, 2, 4);
        if (r < 2 || r > 4) bad = 1;
        if (r == 2) lo24 = 1;
        if (r == 4) hi24 = 1;
        double u = gml_rng_unit(&st);
        if (u < 0.0 || u >= 1.0) bad = 1;
    }
    if (bad || !lo5 || !hi5 || !lo24 || !hi24) {
        printf("FAIL gmlrand bounds/endpoints\n");
        return 1;
    }
    printf("gmlrand: bounds and endpoint checks passed\n");
    return 0;
}
