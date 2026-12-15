/* Small PRNG for the documented random* builtins. splitmix64: deterministic
   for a given seed; randomize() reseeds from the wall clock, tests seed
   directly. Not GameMaker's own generator, just a source of values in the
   documented ranges. */
#ifndef GMLRAND_H
#define GMLRAND_H

#include <stdint.h>

static inline uint64_t gml_rng_next(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/* Unit draw in [0, 1). */
static inline double gml_rng_unit(uint64_t *state) {
    return (double)(gml_rng_next(state) >> 11) * (1.0 / 9007199254740992.0);
}

/* irandom(n): integer in [0, n] inclusive. */
static inline int64_t gml_rng_irandom(uint64_t *state, int64_t n) {
    if (n <= 0) return 0;
    return (int64_t)(gml_rng_next(state) % (uint64_t)(n + 1));
}

/* irandom_range(a, b): integer in [a, b] inclusive. */
static inline int64_t gml_rng_irandom_range(uint64_t *state, int64_t a,
                                            int64_t b) {
    if (b <= a) return a;
    return a + (int64_t)(gml_rng_next(state) % (uint64_t)(b - a + 1));
}

#endif
