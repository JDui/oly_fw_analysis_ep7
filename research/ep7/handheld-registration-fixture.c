#include "stack.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 5200, HEIGHT = 3904, STRIDE = 8320, SIZE = STRIDE * HEIGHT };
static uint8_t raw[4][SIZE];
#ifdef EP7_TEST_ROLL
static uint8_t output[SIZE];
#endif
static Ep7HandheldScratch scratch;
static Ep7HandheldStack stack;

static unsigned texture(int x, int y)
{
    uint32_t bits = 2654435761u * (uint32_t)(x + 517) + 2246822519u * (uint32_t)(y + 653);
    bits ^= bits >> 15;
    bits *= 3266489917u;
    bits ^= bits >> 16;
    return 800 + (bits >> 22);
}

static unsigned field(int x, int y, unsigned level)
{
    unsigned n = 1u << level, px = (unsigned)x & (n - 1), py = (unsigned)y & (n - 1);
    int ux = x >> level, uy = y >> level;
    unsigned top = (n - px) * texture(ux, uy) + px * texture(ux + 1, uy);
    unsigned bottom = (n - px) * texture(ux, uy + 1) + px * texture(ux + 1, uy + 1);
    return ((n - py) * top + py * bottom) >> (2 * level);
}

/* Sample the same continuous scene through shifted and rotated coordinate
 * systems. Only the spatial scene moves. The CFA offsets stay on the sensor. */
static void expose(unsigned frame, int tx, int ty, int roll, int flat)
{
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x += 2) {
            unsigned pair[2];
            for (int i = 0; i < 2; i++) {
                int column = x + i;
                int qx = 4 * column - tx, qy = 4 * y - ty;
                int mx = qx + (((qy - 2 * HEIGHT) * roll + 8192) >> 14);
                int my = qy - (((qx - 2 * WIDTH) * roll + 8192) >> 14);
                pair[i] = flat ? 1530u : (6 * field(mx, my, 8) + 2 * field(mx, my, 5)) / 8 +
                                         100 * ((y & 1) * 2 + (column & 1));
            }
            uint8_t *dst = raw[frame] + y * STRIDE + x / 10 * 16 + (x % 10) / 2 * 3;
            dst[0] = (uint8_t)pair[0];
            dst[1] = (uint8_t)((pair[0] >> 8) | (pair[1] << 4));
            dst[2] = (uint8_t)(pair[1] >> 4);
        }
}

int main(void)
{
    const Ep7HandheldGeometry geometry = {WIDTH, HEIGHT, 16, 16, 5184, 3888};
    expose(0, 0, 0, 0, 0);
    expose(1, 214, -131, 162, 0);
    expose(2, -486, 266, -198, 0);
    expose(3, 0, 0, 0, 1);
    const uint8_t *ordered[] = {raw[0], raw[1], raw[2], raw[3]};
    unsigned count = ep7_handheld_prepare(&geometry, ordered, 4, &scratch, &stack, NULL);
    printf("retained=%u matched=%u phase=%u\n", count, scratch.matched, scratch.phase_diverse);
#ifdef EP7_TEST_ROLL
    if (count != 3 || stack.frames[1].raw != raw[1] || stack.frames[2].raw != raw[2] ||
        (scratch.local_fit & 6u) != 6u)
        return 1;
    const int expected[2][3] = {{214, -131, 162}, {-486, 266, -198}};
    for (unsigned i = 1; i < count; i++) {
        const Ep7HandheldFrame *frame = &stack.frames[i];
        printf("frame %u: %d %d roll %d\n", i, frame->x_q4, frame->y_q4, frame->roll_q14);
        int dx = frame->x_q4 - expected[i - 1][0], dy = frame->y_q4 - expected[i - 1][1];
        int roll = frame->roll_q14 - expected[i - 1][2];
        if (dx < -6 || dx > 6 || dy < -6 || dy > 6 || roll < -20 || roll > 20)
            return 1;
    }
    if (!ep7_handheld_merge_rows(&geometry, &stack, output, 0, HEIGHT, 22) ||
        !memcmp(output + STRIDE * 768, raw[0] + STRIDE * 768, STRIDE) ||
        memcmp(output, raw[0], 16 * STRIDE))
        return 1;
    const uint8_t *flat_reference[] = {raw[3], raw[1], raw[2]};
    return ep7_handheld_prepare(&geometry, flat_reference, 3, &scratch, &stack, NULL) != 1;
#else
    return count != 1;
#endif
}
