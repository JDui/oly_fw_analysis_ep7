#ifndef EP7_REC_HANDHELD_STACK_H
#define EP7_REC_HANDHELD_STACK_H

#include <stdint.h>

enum {
    EP7_HANDHELD_MAX_FRAMES = 4,
    EP7_HANDHELD_MAX_INPUT_FRAMES = 7,
    EP7_HANDHELD_SEARCH_CELLS = 12,
    EP7_HANDHELD_TEMPLATE_RADIUS = 8,
    EP7_HANDHELD_PATCH_SIDE = 2 * (EP7_HANDHELD_SEARCH_CELLS + EP7_HANDHELD_TEMPLATE_RADIUS + 1) + 1,
    EP7_HANDHELD_SEARCH_SIDE = 2 * EP7_HANDHELD_SEARCH_CELLS + 1,
};

/* Packed rows use 16 bytes per 10 pixels. The crop is in raw coordinates. */
typedef struct {
    unsigned width, height;
    unsigned left, top, right, bottom;
} Ep7HandheldGeometry;

typedef struct {
    const uint8_t *raw;
    int x, y;
} Ep7HandheldFrame;

typedef struct {
    unsigned count;
    Ep7HandheldFrame frames[EP7_HANDHELD_MAX_FRAMES];
} Ep7HandheldStack;

/* Scratch for one pairwise registration. Allocate outside the camera task stack. */
typedef struct {
    uint16_t patch[EP7_HANDHELD_PATCH_SIDE][EP7_HANDHELD_PATCH_SIDE];
    uint16_t costs[EP7_HANDHELD_SEARCH_SIDE][EP7_HANDHELD_SEARCH_SIDE];
} Ep7HandheldScratch;

/* Returns the number of frames retained, including the first input as reference.
 * Every input must be an immutable, same-exposure frame of the specified geometry. */
unsigned ep7_handheld_prepare(const Ep7HandheldGeometry *geometry,
                              const uint8_t *const *raw, unsigned count,
                              Ep7HandheldScratch *scratch, Ep7HandheldStack *stack);

/* Writes [first, last) into a distinct full-size raw buffer. Nonoverlapping row
 * ranges can be processed independently. noise_floor is in 12-bit sensor codes. */
int ep7_handheld_merge_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor);

#endif
