/**
 * ptc-bitmap-internal.h - internal access to the opaque bitmap
 *
 * Not installed; used only by the core image reader.
 */

#ifndef PTC_BITMAP_INTERNAL_H
#define PTC_BITMAP_INTERNAL_H

#include "ptc-bitmap.h"

#if defined(__GNUC__) || defined(__clang__)
# define PTC_POPCOUNTL __builtin_popcountl
#else
static inline int ptc_popcountl(unsigned long v)
{
    int n = 0;
    while (v != 0) {
        v &= v - 1;
        n++;
    }
    return n;
}
# define PTC_POPCOUNTL ptc_popcountl
#endif

#define PTC_BITS_PER_WORD ((unsigned int)(8 * sizeof(unsigned long)))

struct PtcBitmap {
    uint64_t block_count;
    uint64_t used_count;
    size_t word_count;
    unsigned long *words;
};

/* Recompute used_count and mask unused bits in the last word. */
void ptc_bitmap_normalize(PtcBitmap *self);

#endif /* PTC_BITMAP_INTERNAL_H */
