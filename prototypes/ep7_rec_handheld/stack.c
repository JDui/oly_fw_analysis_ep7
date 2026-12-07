#include "stack.h"

enum {
    GROUP_PIXELS = 10,
    GROUP_BYTES = 16,
    PAIR_BYTES = 3,
    RAW_MAX = 4095,
    SEARCH = EP7_HANDHELD_SEARCH_CELLS,
    COARSE_SCALE = 4,
    MAX_SHIFT = 2 * SEARCH * COARSE_SCALE - 1,
    TEMPLATE_RADIUS = EP7_HANDHELD_TEMPLATE_RADIUS,
    PATCH_RADIUS = EP7_HANDHELD_PATCH_SIDE / 2,
    TEMPLATE_STEP = 4,
    TEMPLATE_SIDE = 2 * TEMPLATE_RADIUS / TEMPLATE_STEP + 1,
    TEMPLATE_SAMPLES = TEMPLATE_SIDE * TEMPLATE_SIDE,
    ANCHORS = 9,
};

typedef struct {
    const uint8_t *bytes;
    unsigned pair;
} RawCursor;

typedef struct {
    const uint8_t *base;
    uint8_t offsets[5];
} PairSpan;

typedef struct {
    PairSpan near, far, before, after, minor;
    unsigned fraction, blur, correction;
} PhasePair;

typedef struct { int x, y; } Offset;

static unsigned distance(int a, int b)
{
    return a >= b ? (unsigned)a - (unsigned)b : (unsigned)b - (unsigned)a;
}

static unsigned odd(int value)
{
    return (unsigned)value & 1u;
}

static int even_floor(int value)
{
    return value - (int)odd(value);
}

/* Same-colour Bayer samples are eight quarter-pixels apart. */
static int bayer_floor(int q4)
{
    return (q4 - (int)((unsigned)q4 & 7u)) / 4;
}

static unsigned row_bytes(const Ep7HandheldGeometry *geometry)
{
    return geometry->width / GROUP_PIXELS * GROUP_BYTES;
}

/* A packed pair becomes two 16-bit lanes, with room for four 12-bit samples
 * per lane when adding bilinear taps or summing a four-frame stack. */
static inline uint32_t read_pair(const uint8_t *bytes)
{
    uint32_t middle = bytes[1];
    return bytes[0] | ((middle & 0x0f) << 8) |
           (((middle >> 4) | ((uint32_t)bytes[2] << 4)) << 16);
}

static inline void write_pair(uint8_t *bytes, unsigned low, unsigned high)
{
    bytes[0] = (uint8_t)low;
    bytes[1] = (uint8_t)((low >> 8) | (high << 4));
    bytes[2] = (uint8_t)(high >> 4);
}

static RawCursor cursor_at(const uint8_t *row, unsigned column)
{
    unsigned pair = (column % GROUP_PIXELS) / 2;
    return (RawCursor){row + column / GROUP_PIXELS * GROUP_BYTES + pair * PAIR_BYTES, pair};
}

static inline void advance(RawCursor *cursor)
{
    cursor->bytes += PAIR_BYTES;
    if (++cursor->pair == GROUP_PIXELS / 2) {
        cursor->bytes++;
        cursor->pair = 0;
    }
}

static unsigned luminance(uint32_t top, uint32_t bottom)
{
    uint32_t sums = top + bottom;
    return ((sums & 0xffff) + (sums >> 16) + 2) >> 2;
}

/* Registration visits small patches. Keep it compact in the camera overlay
 * and retain the normal speed optimization for the full-frame merge. */
#ifdef __mn10300__
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif
static void make_patch(Ep7HandheldScratch *scratch, const uint8_t *frame,
                       unsigned stride, unsigned x, unsigned y, unsigned scale, unsigned radius)
{
    const uint8_t *row = frame + (y - 2 * radius * scale) * stride;
    for (unsigned r = PATCH_RADIUS-radius; r <= PATCH_RADIUS+radius; r++, row += 2 * scale * stride) {
        RawCursor top = cursor_at(row, x - 2 * radius * scale);
        for (unsigned c = PATCH_RADIUS-radius; c <= PATCH_RADIUS+radius; c++) {
            scratch->patch[r][c] = (uint16_t)luminance(read_pair(top.bytes), read_pair(top.bytes + stride));
            for (unsigned step = 0; step < scale; step++)
                advance(&top);
        }
    }
}

static void get_template(uint16_t *samples, const uint8_t *frame, unsigned stride,
                         unsigned x, unsigned y, unsigned scale)
{
    const uint8_t *row = frame + (y - 2 * TEMPLATE_RADIUS * scale) * stride;
    for (unsigned r = 0; r < TEMPLATE_SIDE; r++, row += 2 * TEMPLATE_STEP * scale * stride) {
        for (unsigned c = 0; c < TEMPLATE_SIDE; c++) {
            unsigned column = x + (2 * TEMPLATE_STEP * c - 2 * TEMPLATE_RADIUS) * scale;
            RawCursor top = cursor_at(row, column);
            *samples++ = (uint16_t)luminance(read_pair(top.bytes), read_pair(top.bytes + stride));
        }
    }
}

static unsigned match_cost(const Ep7HandheldScratch *scratch, const uint16_t *samples,
                           int shift_x, int shift_y)
{
    int x = PATCH_RADIUS - TEMPLATE_RADIUS + even_floor(shift_x) / 2;
    int y = PATCH_RADIUS - TEMPLATE_RADIUS + even_floor(shift_y) / 2;
    unsigned fx = odd(shift_x), fy = odd(shift_y);
    unsigned cost = 0;
    for (unsigned r = 0; r < TEMPLATE_SIDE; r++, y += TEMPLATE_STEP) {
        const uint16_t *row = &scratch->patch[y][x];
        const uint16_t *next = &scratch->patch[y + (int)fy][x];
        for (unsigned c = 0; c < TEMPLATE_SIDE; c++) {
            unsigned column = c * TEMPLATE_STEP;
            unsigned current = (row[column] + row[column + fx] + next[column] + next[column + fx] + 2u) >> 2;
            cost += distance(*samples++, (int)current);
        }
    }
    return (cost + 2) >> 2;
}

/* Compare the same translation across the frame. A smooth patch may be
 * ambiguous by itself while still distinguishing two frame-wide estimates. */
static unsigned cell_cost(const Ep7HandheldScratch *scratch, const uint16_t *samples, int dx, int dy)
{
    unsigned cost = 0;
    for (unsigned r = 0; r < TEMPLATE_SIDE; r++) {
        const uint16_t *row = &scratch->patch[PATCH_RADIUS - TEMPLATE_RADIUS + dy + r * TEMPLATE_STEP]
                                            [PATCH_RADIUS - TEMPLATE_RADIUS + dx];
        for (unsigned c = 0; c < TEMPLATE_SIDE; c++)
            cost += distance(*samples++, row[c * TEMPLATE_STEP]);
    }
    return (cost + 2) >> 2;
}

static void anchor_patch(const Ep7HandheldGeometry *g, const uint8_t *ref, const uint8_t *candidate,
                         Ep7HandheldScratch *scratch, unsigned index, unsigned scale, Offset origin,
                         uint16_t *samples, unsigned radius)
{
    unsigned x = (g->left + (g->right - g->left) * (1 + index % 3) / 4) & ~1u;
    unsigned y = (g->top + (g->bottom - g->top) * (1 + index / 3) / 4) & ~1u;
    unsigned stride = row_bytes(g);
    make_patch(scratch, candidate, stride, (unsigned)((int)x + origin.x),
               (unsigned)((int)y + origin.y), scale, radius);
    get_template(samples, ref, stride, x, y, scale);
}

static int search_anchors(const Ep7HandheldGeometry *geometry, const uint8_t *reference,
                          const uint8_t *candidate, Ep7HandheldScratch *scratch,
                          unsigned scale, Offset origin, Offset *shift)
{
    enum { SIDE = EP7_HANDHELD_SEARCH_SIDE, GRID = SIDE * SIDE, LOSS_CAP = 400 };
    uint16_t samples[TEMPLATE_SAMPLES], minimum[ANCHORS], mean[ANCHORS];
    for (unsigned i = 0; i < GRID; i++)
        scratch->joint[i] = 0;
    for (unsigned a = 0; a < ANCHORS; a++) {
        anchor_patch(geometry, reference, candidate, scratch, a, scale, origin, samples, PATCH_RADIUS);
        unsigned low = UINT16_MAX, sum = 0;
        for (int y = -SEARCH; y <= SEARCH; y++) {
            for (int x = -SEARCH; x <= SEARCH; x++) {
                unsigned loss = cell_cost(scratch, samples, x, y);
                scratch->costs[(y + SEARCH) * SIDE + x + SEARCH] = (uint16_t)loss;
                if (loss < low)
                    low = loss;
                sum += loss;
            }
        }
        minimum[a] = (uint16_t)low;
        mean[a] = (uint16_t)(sum / GRID);
        for (unsigned i = 0; i < GRID; i++) {
            unsigned excess = scratch->costs[i] - low;
            scratch->joint[i] += (uint16_t)(excess < LOSS_CAP ? excess : LOSS_CAP);
        }
    }

    unsigned best = 0;
    for (unsigned i = 1; i < GRID; i++)
        if (scratch->joint[i] < scratch->joint[best])
            best = i;
    int bx = (int)(best % SIDE) - SEARCH, by = (int)(best / SIDE) - SEARCH;
    for (unsigned i = 0; i < GRID; i++) {
        if ((distance((int)(i % SIDE) - SEARCH, bx) >= 2 || distance((int)(i / SIDE) - SEARCH, by) >= 2) &&
            scratch->joint[i] <= scratch->joint[best] + 12u + scratch->joint[best] / 8u)
            return 0;
    }

    /* Only regions with a clear improvement over typical displacements may
     * vote. Refine the consensus to a whole sensor pixel using those regions. */
    unsigned support = 0, refine[9] = {0};
    for (unsigned a = 0; a < ANCHORS; a++) {
        anchor_patch(geometry, reference, candidate, scratch, a, scale, origin, samples, PATCH_RADIUS);
        unsigned loss = cell_cost(scratch, samples, bx, by);
        unsigned spread = mean[a] - minimum[a];
        if (loss > TEMPLATE_SAMPLES * 64 || loss + 12u + spread / 4u >= mean[a] ||
            loss > minimum[a] + 12u + spread / 3u)
            continue;
        support++;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                refine[(dy + 1) * 3 + dx + 1] += match_cost(scratch, samples, bx * 2 + dx, by * 2 + dy);
    }
    if (support < 4)
        return 0;
    best = 4;
    for (unsigned i = 0; i < 9; i++)
        if (refine[i] < refine[best])
            best = i;
    *shift = (Offset){bx * 2 + (int)(best % 3) - 1, by * 2 + (int)(best / 3) - 1};
    return distance(shift->x, 0) < 2 * SEARCH && distance(shift->y, 0) < 2 * SEARCH;
}

static int estimate_shift(const Ep7HandheldGeometry *geometry, const uint8_t *reference,
                          const uint8_t *candidate, Ep7HandheldScratch *scratch, Offset *shift)
{
    Offset zero = {0, 0}, coarse;
    if (search_anchors(geometry, reference, candidate, scratch, 1, zero, shift))
        return 1;

    /* Keep all nine coarse patches inside the crop. This margin also covers
     * the displaced full-resolution patches used to verify the estimate. */
    unsigned margin = 4 * (2 * PATCH_RADIUS * COARSE_SCALE + 2);
    if (geometry->right - geometry->left < margin || geometry->bottom - geometry->top < margin ||
        !search_anchors(geometry, reference, candidate, scratch, COARSE_SCALE, zero, &coarse))
        return 0;
    coarse.x *= COARSE_SCALE;
    coarse.y *= COARSE_SCALE;
    if ((!coarse.x && !coarse.y) ||
        !search_anchors(geometry, reference, candidate, scratch, 1, coarse, shift))
        return 0;
    shift->x += coarse.x;
    shift->y += coarse.y;
    return distance(shift->x, 0) <= MAX_SHIFT && distance(shift->y, 0) <= MAX_SHIFT;
}

static Offset refine_quarters(const Ep7HandheldGeometry *g, const uint8_t *reference,
                              const uint8_t *candidate, Ep7HandheldScratch *scratch, Offset whole)
{
    Offset origin = {even_floor(whole.x), even_floor(whole.y)};
    uint16_t samples[TEMPLATE_SAMPLES];
    enum { SIDE = 9, RADIUS = 4 };
    for (unsigned i = 0; i < SIDE * SIDE; i++)
        scratch->joint[i] = 0;
    for (unsigned a = 0; a < ANCHORS; a++) {
        anchor_patch(g, reference, candidate, scratch, a, 1, origin, samples, TEMPLATE_RADIUS + 2);
        for (int y = -RADIUS; y <= RADIUS; y++) {
            int qy = 4 * (whole.y - origin.y) + y;
            unsigned fy = (unsigned)qy & 7u;
            for (int x = -RADIUS; x <= RADIUS; x++) {
                int qx = 4 * (whole.x - origin.x) + x;
                unsigned fx = (unsigned)qx & 7u;
                unsigned cost = 0;
                for (unsigned r = 0; r < TEMPLATE_SIDE; r++) {
                    unsigned row = PATCH_RADIUS - TEMPLATE_RADIUS + bayer_floor(qy) / 2 + r * TEMPLATE_STEP;
                    for (unsigned c = 0; c < TEMPLATE_SIDE; c++) {
                        unsigned col = PATCH_RADIUS - TEMPLATE_RADIUS + bayer_floor(qx) / 2 + c * TEMPLATE_STEP;
                        const uint16_t *p = &scratch->patch[row][col], *q = &scratch->patch[row + 1][col];
                        unsigned top = (8 - fx) * p[0] + fx * p[1];
                        unsigned bottom = (8 - fx) * q[0] + fx * q[1];
                        cost += distance(64 * samples[r * TEMPLATE_SIDE + c], (int)((8 - fy) * top + fy * bottom));
                    }
                }
                cost = (cost + 32) / 64;
                scratch->joint[(y + RADIUS) * SIDE + x + RADIUS] += (uint16_t)(cost < 6400 ? cost : 6400);
            }
        }
    }
    unsigned best = SIDE * SIDE / 2;
    for (unsigned i = 0; i < SIDE * SIDE; i++)
        if (scratch->joint[i] < scratch->joint[best])
            best = i;
    return (Offset){4 * whole.x + (int)(best % SIDE) - RADIUS,
                    4 * whole.y + (int)(best / SIDE) - RADIUS};
}

static int valid_geometry(const Ep7HandheldGeometry *geometry)
{
    /* Quarter-frame anchors must fit their patch even after rounding down. */
    unsigned min_crop = 4 * (2 * PATCH_RADIUS + 2);
    return geometry && geometry->width <= 8192 && geometry->height <= 8192 &&
           geometry->width % GROUP_PIXELS == 0 &&
           geometry->left <= geometry->right && geometry->right <= geometry->width &&
           geometry->top <= geometry->bottom && geometry->bottom <= geometry->height &&
           geometry->right - geometry->left >= min_crop && geometry->bottom - geometry->top >= min_crop;
}

unsigned ep7_handheld_prepare(const Ep7HandheldGeometry *geometry,
                              const uint8_t *const *raw, unsigned count,
                              Ep7HandheldScratch *scratch, Ep7HandheldStack *stack,
                              int (*candidate_done)(unsigned index))
{
    if (!stack)
        return 0;
    stack->count = 0;
    if (!valid_geometry(geometry) || !raw || !scratch || count < 2 || count > EP7_HANDHELD_MAX_INPUT_FRAMES)
        return 0;
    for (unsigned i = 0; i < count; i++) {
        if (!raw[i])
            return 0;
        for (unsigned j = 0; j < i; j++) {
            if (raw[i] == raw[j])
                return 0;
        }
    }

    stack->frames[0] = (Ep7HandheldFrame){raw[0], 0, 0};
    stack->count = 1;
    int diverse = 0;
    for (unsigned i = 1; i < count; i++) {
        Offset shift;
        if (estimate_shift(geometry, raw[0], raw[i], scratch, &shift)) {
            shift = refine_quarters(geometry, raw[0], raw[i], scratch, shift);
            unsigned fx = (unsigned)shift.x & 7u, fy = (unsigned)shift.y & 7u;
            diverse |= (fx >= 2 && fx <= 6) || (fy >= 2 && fy <= 6);
            if (stack->count < EP7_HANDHELD_MAX_FRAMES)
                stack->frames[stack->count++] = (Ep7HandheldFrame){raw[i], shift.x, shift.y};
            else if (diverse)
                stack->frames[stack->count - 1] = (Ep7HandheldFrame){raw[i], shift.x, shift.y};
        }
        if (candidate_done && !candidate_done(i)) {
            stack->count = 0;
            return 0;
        }
        if (diverse && stack->count == EP7_HANDHELD_MAX_FRAMES)
            break;
    }
    if (!diverse)
        stack->count = 1;
    return stack->count;
}

#ifdef __mn10300__
#pragma GCC pop_options
#endif

static unsigned clamp_raw(int value)
{
    if (value < 0)
        return 0;
    return value > RAW_MAX ? RAW_MAX : (unsigned)value;
}

static void copy_bytes(uint8_t *dest, const uint8_t *source, unsigned length)
{
    for (unsigned i = 0; i < length; i++)
        dest[i] = source[i];
}

/* A shift repeats at each 10-pixel packing boundary. Compute the five
 * byte offsets once per row, including the pad byte at a source boundary. */
static PairSpan span(const uint8_t *row, unsigned column)
{
    RawCursor at = cursor_at(row, column);
    PairSpan result;
    result.base = at.bytes;
    for (unsigned i = 0; i < 5; i++) {
        result.offsets[i] = (uint8_t)(at.bytes - result.base);
        advance(&at);
    }
    return result;
}

static void phase_pair(PhasePair *s, const Ep7HandheldFrame *f, const uint8_t *ref,
                            unsigned stride, unsigned row, unsigned left)
{
    unsigned fx = (unsigned)f->x_q4 & 7u, fy = (unsigned)f->y_q4 & 7u;
    int sx = fx >= 4 ? -1 : 1, sy = fy >= 4 ? -1 : 1;
    int dx = bayer_floor(f->x_q4) + (fx >= 4 ? 2 : 0);
    int dy = bayer_floor(f->y_q4) + (fy >= 4 ? 2 : 0);
    unsigned wx = fx >= 4 ? 8 - fx : fx, wy = fy >= 4 ? 8 - fy : fy;
    unsigned horizontal = wx >= wy;
    unsigned major = horizontal ? wx : wy, minor = horizontal ? wy : wx;
    int diagonal = minor && 2 * minor >= major;
    int vx = major && (horizontal || diagonal) ? sx : 0;
    int vy = major && (!horizontal || diagonal) ? sy : 0;
    int remainder = (diagonal ? (int)major : 0) - (int)minor;
    int sign = remainder >= 0 ? 1 : -1;
    int mx = horizontal ? 0 : sign * sx, my = horizontal ? sign * sy : 0;
    if (!remainder)
        mx = my = 0;
    const uint8_t *source = f->raw + ((int)row + dy) * (int)stride;
    unsigned column = (unsigned)((int)left + dx);
    int step = 2 * (int)stride;
    s->near = span(source, column);
    s->far = span(source + vy * step, (unsigned)((int)column + 2 * vx));
    s->before = span(ref - vy * step, (unsigned)((int)left - 2 * vx));
    s->after = span(ref + vy * step, (unsigned)((int)left + 2 * vx));
    s->minor = span(ref + my * step, (unsigned)((int)left + 2 * mx));
    s->fraction = major;
    s->blur = (major * (8 - major) + 4) >> 3;
    s->correction = (unsigned)(remainder * sign);
}

static inline uint32_t span_read(const PairSpan *s, unsigned group, unsigned pair)
{
    return read_pair(s->base + group + s->offsets[pair]);
}

static void merge_row(const Ep7HandheldStack *stack, uint8_t *dest, unsigned stride,
                      unsigned row, unsigned left, unsigned right, unsigned noise_floor)
{
    const uint8_t *ref = stack->frames[0].raw + row * stride;
    unsigned first = left / 10 * 16, last = right / 10 * 16;
    copy_bytes(dest, ref, first);
    copy_bytes(dest + last, ref + last, stride - last);
    PhasePair phases[EP7_HANDHELD_MAX_FRAMES - 1];
    for (unsigned i = 1; i < stack->count; i++)
        phase_pair(&phases[i-1], &stack->frames[i], ref, stride, row, left);
    /* Interpolate the measured samples along the closest Bayer axis or
     * diagonal. Correct its one-dimensional blur and the remaining cross-axis
     * offset on the reference. All coefficients are fixed across the row. */
    for (unsigned group = 0; group < last - first; group += 16) {
        for (unsigned pair = 0; pair < 5; pair++) {
            unsigned byte = first + group + pair * 3;
            uint32_t base = read_pair(ref + byte);
            unsigned tolerance = noise_floor + (((base & RAW_MAX) + (base >> 16)) >> 7);
            uint32_t limit = tolerance * 0x00010001u;
            uint32_t acc = (base << 2) + 0x20002000u;
            for (unsigned i = 0; i + 1 < stack->count; i++) {
                const PhasePair *s = &phases[i];
                uint32_t a = span_read(&s->near, group, pair);
                uint32_t predicted = base;
                if (s->fraction) {
                    uint32_t b = span_read(&s->far, group, pair);
                    a = ((8 - s->fraction) * a + s->fraction * b + 0x00040004u) >> 3;
                    uint32_t neighbours = span_read(&s->before, group, pair) + span_read(&s->after, group, pair);
                    /* Coefficients sum to eight, so both 12-bit channels fit
                     * their 16-bit lanes throughout the prediction. */
                    predicted = base * (8 - 2 * s->blur - s->correction) + neighbours * s->blur;
                    if (s->correction)
                        predicted += s->correction * span_read(&s->minor, group, pair);
                    predicted = (predicted + 0x00040004u) >> 3;
                }
                a &= 0x0fff0fffu;
                predicted &= 0x0fff0fffu;
                uint32_t delta = 0x10001000u + a - predicted;
                /* The two 16-bit lanes carry independent residuals biased
                 * by 4096. Bit 15 tests each end of the motion tolerance. */
                uint32_t outside = (delta + (0x6fff6fffu - limit)) |
                                   ((0x8fff8fffu - limit) - delta);
                uint32_t clipping = (a + 0x00010001u) ^ (base + 0x00010001u);
                if (!(outside & 0x80008000u) && !(clipping & 0x10001000u))
                    acc += delta - 0x10001000u;
            }
            /* Give each independent measurement one quarter, anchoring the
             * update to the reference when either candidate is rejected. */
            int low = ((int)(acc & 65535) - 8192 + 2) >> 2;
            int high = ((int)(acc >> 16) - 8192 + 2) >> 2;
            write_pair(dest + byte, clamp_raw(low), clamp_raw(high));
        }
        dest[first + group + 15] = ref[first + group + 15];
    }
}

static int separate_buffers(const void *a, const void *b, unsigned length)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return (x > y ? x - y : y - x) >= length;
}

int ep7_handheld_render_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor)
{
    if (!valid_geometry(geometry) || !stack || !output || first > last || last > geometry->height ||
        stack->count < 1 || stack->count > EP7_HANDHELD_MAX_FRAMES || noise_floor > RAW_MAX)
        return 0;

    unsigned stride = row_bytes(geometry);
    int left = (int)geometry->left + 2, top = (int)geometry->top + 2;
    int right = (int)geometry->right - 2, bottom = (int)geometry->bottom - 2;
    for (unsigned i = 0; i < stack->count; i++) {
        const Ep7HandheldFrame *frame = &stack->frames[i];
        if (!frame->raw ||
            distance(frame->x_q4, 0) > 4 * (MAX_SHIFT + 1) || distance(frame->y_q4, 0) > 4 * (MAX_SHIFT + 1))
            return 0;
        int dx = bayer_floor(frame->x_q4), dy = bayer_floor(frame->y_q4);
        int frame_left = (int)geometry->left - dx;
        int frame_right = (int)geometry->right - dx - (frame->x_q4 % 8 != 0) * 2;
        int frame_top = (int)geometry->top - dy;
        int frame_bottom = (int)geometry->bottom - dy - (frame->y_q4 % 8 != 0) * 2;
        if (frame_left > left)
            left = frame_left;
        if (frame_right < right)
            right = frame_right;
        if (frame_top > top)
            top = frame_top;
        if (frame_bottom < bottom)
            bottom = frame_bottom;
    }

    /* Keep complete packed groups in the active overlap. Copy calibration,
     * padding and pixels without a full set of samples from the reference. */
    unsigned aligned_left = (unsigned)(left + GROUP_PIXELS - 1) / GROUP_PIXELS * GROUP_PIXELS;
    unsigned aligned_right = (unsigned)right / GROUP_PIXELS * GROUP_PIXELS;
    for (unsigned row = first; row < last; row++) {
        uint8_t *dest = output + (row - first) * stride;
        if (stack->count > 1 && aligned_left < aligned_right && row >= (unsigned)top && row < (unsigned)bottom) {
            merge_row(stack, dest, stride, row, aligned_left, aligned_right, noise_floor);
        } else {
            copy_bytes(dest, stack->frames[0].raw + row * stride, stride);
        }
    }
    return 1;
}


int ep7_handheld_merge_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor)
{
    if (!valid_geometry(geometry) || !stack || !output || stack->count > EP7_HANDHELD_MAX_FRAMES ||
        first > last || last > geometry->height)
        return 0;
    unsigned stride = row_bytes(geometry);
    for (unsigned i = 0; i < stack->count; i++)
        if (!separate_buffers(output, stack->frames[i].raw, stride * geometry->height))
            return 0;
    return ep7_handheld_render_rows(geometry, stack, output + first * stride, first, last, noise_floor);
}
