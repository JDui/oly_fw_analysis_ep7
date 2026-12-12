#ifndef EP7_REC_HANDHELD_STACK_H
#define EP7_REC_HANDHELD_STACK_H

#include <stdint.h>

enum {
    EP7_HANDHELD_MAX_FRAMES = 3,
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
    int x_q4, y_q4; /* Measured translation in quarter sensor pixels. */
    int roll_q14;   /* Small rotation around the center of the active area. */
} Ep7HandheldFrame;

typedef struct {
    unsigned count;
    Ep7HandheldFrame frames[EP7_HANDHELD_MAX_FRAMES];
} Ep7HandheldStack;

/* Scratch for one pairwise registration. Allocate outside the camera task stack. */
typedef struct {
    uint16_t patch[EP7_HANDHELD_PATCH_SIDE][EP7_HANDHELD_PATCH_SIDE];
    uint16_t costs[EP7_HANDHELD_SEARCH_SIDE * EP7_HANDHELD_SEARCH_SIDE];
    uint16_t joint[EP7_HANDHELD_SEARCH_SIDE * EP7_HANDHELD_SEARCH_SIDE];
    unsigned tried, matched, phase_diverse; /* One bit per input in call order. */
    unsigned local_fit;                    /* Matches accepted by local correspondences. */
} Ep7HandheldScratch;

enum {
    TILE_GROUPS = 8,
    TILE_ROWS = 4,
    TILE_PAIRS = TILE_GROUPS * 5,
    TILE_PITCH = TILE_PAIRS + 2,
};

/* Caller-owned workspace for the camera's small helper-task stacks.
 * Allow one private workspace per concurrently rendered row range. */
typedef struct {
    uint32_t reference[(TILE_ROWS + 4) * TILE_PITCH];
    uint32_t candidate[(TILE_ROWS + 2) * TILE_PITCH];
    uint32_t acc[TILE_ROWS * TILE_PAIRS];
} Ep7HandheldRenderScratch;

/* Returns the number of frames retained, including the first input as reference.
 * Every input must be an immutable, same-exposure frame of the specified geometry.
 * Returns one if no aligned frame supplies a sufficiently different Bayer phase.
 * A callback returning zero cancels before the next candidate can be read. */
unsigned ep7_handheld_prepare(const Ep7HandheldGeometry *geometry,
                              const uint8_t *const *raw, unsigned count,
                              Ep7HandheldScratch *scratch, Ep7HandheldStack *stack,
                              int (*candidate_done)(unsigned index));

/* Central 2592 x 1944 at native sampling. Keep the containing groups of
 * ten pixels for packing, but never merge across the active crop boundary. */
enum {
    TELE_TOP = 980, TELE_ROWS = 1944, TELE_LEFT = 1304, TELE_WIDTH = 2592,
    TELE_BYTE_OFFSET = (TELE_LEFT / 10) * 16,
    TELE_PITCH = ((TELE_LEFT + TELE_WIDTH + 9) / 10) * 16 - TELE_BYTE_OFFSET,
};
extern const Ep7HandheldGeometry ep7_tele_geometry;

/* first is a crop-relative multiple of four. Output is four compact rows. */
int ep7_handheld_tele_rows(const Ep7HandheldStack *stack, uint8_t *strip,
                           unsigned first, void *scratch);

/* Render a strip into independent storage beginning at its first byte. */
int ep7_handheld_render_rows(const Ep7HandheldGeometry *geometry,
                             const Ep7HandheldStack *stack, uint8_t *strip,
                             unsigned first, unsigned last, unsigned noise_floor);

int ep7_handheld_render_rows_scratch(const Ep7HandheldGeometry *geometry,
                                     const Ep7HandheldStack *stack, uint8_t *strip,
                                     unsigned first, unsigned last, unsigned noise_floor,
                                     Ep7HandheldRenderScratch *scratch);

/* Writes [first, last) into a distinct full-size raw buffer. Nonoverlapping row
 * ranges can be processed independently. noise_floor is in 12-bit sensor codes. */
int ep7_handheld_merge_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor);

#endif
