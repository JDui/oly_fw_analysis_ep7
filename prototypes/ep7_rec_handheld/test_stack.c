#include "stack.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 5200, HEIGHT = 3904, STRIDE = WIDTH / 10 * 16, SIZE = STRIDE * HEIGHT };

static uint8_t burst[4][SIZE];
static uint8_t output[SIZE];
static Ep7HandheldScratch scratch;

static unsigned texture(int x, int y)
{
    uint32_t seed = (uint32_t)(x + 63) * 3448473137u ^ (uint32_t)(y + 29) * 2128114129u;
    seed ^= seed >> 17;
    seed *= 15371839u;
    return (seed >> 22) + 1200u;
}

static unsigned clean(int x, int y)
{
    unsigned cx = (unsigned)x & 15u, cy = (unsigned)y & 15u;
    unsigned top = (16 - cx) * texture(x / 16, y / 16) + cx * texture(x / 16 + 1, y / 16);
    unsigned bottom = (16 - cx) * texture(x / 16, y / 16 + 1) + cx * texture(x / 16 + 1, y / 16 + 1);
    return ((16 - cy) * top + cy * bottom) / 256;
}

static unsigned cfa_bias(unsigned x, unsigned y)
{
    static const unsigned bias[2][2] = {{92, 213}, {220, 312}};
    return bias[y % 2][x % 2];
}

static void make_frame(uint8_t *frame, int dx, int dy, unsigned index)
{
    uint32_t noise = 5457 + index * 71173;
    for (unsigned y = 0; y < HEIGHT; y++) {
        for (unsigned x = 0; x < WIDTH; x++) {
            int ref_x = (int)x + 64 - dx, ref_y = (int)y + 64 - dy;
            unsigned raw = clean(ref_x, ref_y) + cfa_bias(x, y);
            noise = noise * 1664525u + 1013904223u;
            if (index && ref_x >= 101 && ref_x < 139 && ref_y >= 113 && ref_y < 150)
                raw += 600;
            raw = index == 3 ? 1900 : raw - 25 + (noise >> 16) % 51;
            uint8_t *bytes = frame + y * STRIDE + x / 10 * 16 + (x % 10) / 2 * 3;
            if (x % 2 == 0) {
                bytes[0] = (uint8_t)raw;
                bytes[1] = (uint8_t)(raw >> 8);
            } else {
                bytes[1] |= (uint8_t)(raw << 4);
                bytes[2] = (uint8_t)(raw >> 4);
            }
            frame[y * STRIDE + x / 10 * 16 + 15] = (uint8_t)(0xd0u + index);
        }
    }
}

static int sample(const uint8_t *frame, unsigned x, unsigned y)
{
    const uint8_t *bytes = frame + y * STRIDE + x / 10 * 16 + (x % 10) / 2 * 3;
    return x % 2 ? (bytes[1] >> 4) + (bytes[2] << 4) : bytes[0] + ((bytes[1] & 15) << 8);
}

int main(void)
{
    Ep7HandheldGeometry geometry = {WIDTH, HEIGHT, 8, 8, WIDTH - 8, HEIGHT - 8};
    const uint8_t *frames[] = {burst[0], burst[1], burst[2], burst[3]};
    Ep7HandheldStack stack;
    make_frame(burst[0], 0, 0, 0);
    make_frame(burst[1], 8, -6, 1);
    make_frame(burst[2], -5, 7, 2);
    make_frame(burst[3], 0, 0, 3);

    assert(ep7_handheld_prepare(&geometry, frames, 4, &scratch, &stack) == 3);
    assert(stack.frames[1].x == 8 && stack.frames[1].y == -6);
    assert(stack.frames[2].x == -5 && stack.frames[2].y == 7);
    assert(stack.frames[2].raw == burst[2]);
    assert(!ep7_handheld_merge_rows(&geometry, &stack, burst[0], 0, HEIGHT, 22));
    assert(ep7_handheld_merge_rows(&geometry, &stack, output, 129, HEIGHT, 22));
    assert(ep7_handheld_merge_rows(&geometry, &stack, output, 0, 129, 22));
    assert(!memcmp(output, burst[0], 8 * STRIDE));
    assert(!memcmp(output + (HEIGHT - 8) * STRIDE, burst[0] + (HEIGHT - 8) * STRIDE, 8 * STRIDE));
    for (unsigned y = 0; y < HEIGHT; y++)
        for (unsigned b = 15; b < STRIDE; b += 16)
            assert(output[y * STRIDE + b] == burst[0][y * STRIDE + b]);

    unsigned single_error = 0, stack_error = 0;
    for (unsigned y = 20; y < HEIGHT - 20; y++) {
        for (unsigned x = 20; x < WIDTH - 20; x++) {
            int actual = sample(output, x, y);
            int reference = sample(burst[0], x, y);
            if (x >= 40 && x < 72 && y >= 52 && y < 83) {
                assert(actual == reference);
            } else if (x >= 85 || y >= 93) {
                int ideal = (int)(clean((int)x + 64, (int)y + 64) + cfa_bias(x, y));
                single_error += (unsigned)abs(reference - ideal);
                stack_error += (unsigned)abs(actual - ideal);
            }
        }
    }
    assert(stack_error * 5 < single_error * 4);
    printf("Aligned offsets (8,-6) and (-5,7); static-region absolute error %u to %u\n",
           single_error, stack_error);
    return 0;
}
