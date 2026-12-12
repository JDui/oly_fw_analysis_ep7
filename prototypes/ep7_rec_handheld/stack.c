#include "stack.h"

enum {
    GROUP_PIXELS = 10,
    GROUP_BYTES = 16,
    PAIR_BYTES = 3,
    RAW_MAX = 4095,
    SEARCH = EP7_HANDHELD_SEARCH_CELLS,
    COARSE_SCALE = 4,
    MAX_SHIFT = 2 * SEARCH * COARSE_SCALE - 1,
    WIDE_SCALE = 8,
    LOCAL_MAX_SHIFT = 2 * SEARCH * WIDE_SCALE + 12,
    MAX_ROLL = 320,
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
    uint32_t packed = bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16);
    return (packed & 0xfffu) | ((packed & 0xfff000u) << 4);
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

static Offset anchor_position(const Ep7HandheldGeometry *g, unsigned index)
{
    return (Offset){(int)((g->left + (g->right - g->left) * (1 + index % 3) / 4) & ~1u),
                    (int)((g->top + (g->bottom - g->top) * (1 + index / 3) / 4) & ~1u)};
}

static void anchor_patch(const Ep7HandheldGeometry *g, const uint8_t *ref, const uint8_t *candidate,
                         Ep7HandheldScratch *scratch, unsigned index, unsigned scale, Offset origin,
                         uint16_t *samples, unsigned radius)
{
    Offset p = anchor_position(g, index);
    unsigned stride = row_bytes(g);
    make_patch(scratch, candidate, stride, (unsigned)(p.x + origin.x),
               (unsigned)(p.y + origin.y), scale, radius);
    get_template(samples, ref, stride, (unsigned)p.x, (unsigned)p.y, scale);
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
                              const uint8_t *candidate, Ep7HandheldScratch *scratch, Offset whole,
                              unsigned first_anchor, unsigned end_anchor)
{
    Offset origin = {even_floor(whole.x), even_floor(whole.y)};
    uint16_t samples[TEMPLATE_SAMPLES];
    enum { SIDE = 9, RADIUS = 4 };
    for (unsigned i = 0; i < SIDE * SIDE; i++)
        scratch->joint[i] = 0;
    for (unsigned a = first_anchor; a < end_anchor; a++) {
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

static int roll_offset(int pixels, int roll)
{
    return (pixels * roll + 2048) >> 12;
}

typedef struct {
    Offset location, shift;
} LocalMatch;

static int local_patch_match(const Ep7HandheldGeometry *g, const uint8_t *ref, const uint8_t *candidate,
                             Ep7HandheldScratch *scratch, unsigned anchor, unsigned scale,
                             int radius, Offset center, Offset *shift)
{
    uint16_t samples[TEMPLATE_SAMPLES];
    unsigned side = (unsigned)(2 * radius + 1);
    anchor_patch(g, ref, candidate, scratch, anchor, scale, center, samples, TEMPLATE_RADIUS + radius + 1);
    unsigned best = UINT16_MAX;
    Offset offset = {0, 0};
    for (int y = -radius; y <= radius; y++)
        for (int x = -radius; x <= radius; x++) {
            unsigned loss = cell_cost(scratch, samples, x, y);
            scratch->costs[(y + radius) * side + x + radius] = (uint16_t)loss;
            if (loss < best) {
                best = loss;
                offset = (Offset){x, y};
            }
        }
    if (distance(offset.x, 0) == (unsigned)radius || distance(offset.y, 0) == (unsigned)radius ||
        best > TEMPLATE_SAMPLES * (scale == 1 ? 64u : 96u))
        return 0;
    for (int y = -radius; y <= radius; y++)
        for (int x = -radius; x <= radius; x++)
            if ((distance(offset.x, x) >= 2 || distance(offset.y, y) >= 2) &&
                scratch->costs[(y + radius) * side + x + radius] <= best + 12 + best / 8)
                return 0;

    Offset whole = {0, 0};
    unsigned loss = UINT16_MAX;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            unsigned refined = match_cost(scratch, samples, 2 * offset.x + x, 2 * offset.y + y);
            if (refined < loss) {
                whole = (Offset){2 * offset.x + x, 2 * offset.y + y};
                loss = refined;
            }
        }
    *shift = (Offset){center.x + whole.x * (int)scale, center.y + whole.y * (int)scale};
    return 1;
}

static Offset translation(const LocalMatch *match, int roll)
{
    return (Offset){match->shift.x + roll_offset(match->location.y, roll),
                    match->shift.y - roll_offset(match->location.x, roll)};
}

static int local_alignment(const Ep7HandheldGeometry *g, const uint8_t *ref, const uint8_t *candidate,
                           Ep7HandheldScratch *scratch, Offset *shift, int *roll)
{
    unsigned scale = WIDE_SCALE;
    unsigned side = g->right - g->left;
    if (g->bottom - g->top < side)
        side = g->bottom - g->top;
    if (side < 4 * (2 * PATCH_RADIUS * scale + 2))
        scale = COARSE_SCALE;
    if (side < 4 * (2 * PATCH_RADIUS * scale + 2))
        return 0;

    LocalMatch matches[ANCHORS];
    unsigned count = 0;
    Offset center = {(int)(g->left + g->right) / 2, (int)(g->top + g->bottom) / 2};
    for (unsigned a = 0; a < ANCHORS; a++) {
        Offset estimate, fine;
        if (!local_patch_match(g, ref, candidate, scratch, a, scale, SEARCH, (Offset){0, 0}, &estimate))
            continue;
        /* The full-resolution check rejects a coarse alias or a patch whose
         * source is occluded. Only these independently verified offsets vote. */
        if (!local_patch_match(g, ref, candidate, scratch, a, 1, 6, estimate, &fine))
            continue;
        Offset p = anchor_position(g, a);
        matches[count++] = (LocalMatch){{p.x - center.x, p.y - center.y},
            refine_quarters(g, ref, candidate, scratch, fine, a, a + 1)};
    }

    unsigned best_count = 0, best_error = UINT32_MAX;
    for (unsigned a = 0; a < count; a++) {
        for (unsigned b = a + 1; b < count; b++) {
            /* Scale coordinates before fitting to keep the cross product in
             * 32 bits on MN10300. The pose itself stays in quarter pixels. */
            int dx = (matches[b].location.x - matches[a].location.x) / 16;
            int dy = (matches[b].location.y - matches[a].location.y) / 16;
            int span = dx * dx + dy * dy;
            if (span == 0)
                continue;
            int vx = matches[b].shift.x - matches[a].shift.x;
            int vy = matches[b].shift.y - matches[a].shift.y;
            int angle = 256 * (vy * dx - vx * dy) / span;
            if (distance(angle, 0) > MAX_ROLL)
                continue;
            Offset model = translation(&matches[a], angle), sum = {0, 0};
            unsigned support = 0, error = 0;
            for (unsigned i = 0; i < count; i++) {
                Offset t = translation(&matches[i], angle);
                unsigned ex = distance(t.x, model.x), ey = distance(t.y, model.y);
                if (ex <= 5 && ey <= 5) {
                    support++;
                    error += ex + ey;
                    sum.x += t.x;
                    sum.y += t.y;
                }
            }
            if (support > best_count || (support == best_count && error < best_error)) {
                best_count = support;
                best_error = error;
                *shift = (Offset){sum.x / (int)support, sum.y / (int)support};
                *roll = angle;
            }
        }
    }
    return best_count >= 4 && distance(shift->x, 0) <= 4 * LOCAL_MAX_SHIFT &&
           distance(shift->y, 0) <= 4 * LOCAL_MAX_SHIFT;
}

static int diverse_shift(Offset shift)
{
    unsigned x = (unsigned)shift.x & 7u, y = (unsigned)shift.y & 7u;
    return (x >= 2 && x <= 6) || (y >= 2 && y <= 6);
}

static int has_phase(const Ep7HandheldGeometry *g, Offset shift, int roll)
{
    if (diverse_shift(shift))
        return 1;
    if (!roll)
        return 0;
    int center_x = (int)(g->left + g->right) / 2;
    int center_y = (int)(g->top + g->bottom) / 2;
    unsigned votes = 0;
    for (unsigned a = 0; a < ANCHORS; a++) {
        Offset p = anchor_position(g, a);
        votes += diverse_shift((Offset){shift.x - roll_offset(p.y - center_y, roll),
                                        shift.y + roll_offset(p.x - center_x, roll)});
    }
    return votes >= 3;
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
    scratch->tried = scratch->matched = scratch->phase_diverse = scratch->local_fit = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!raw[i])
            return 0;
        for (unsigned j = 0; j < i; j++) {
            if (raw[i] == raw[j])
                return 0;
        }
    }

    stack->frames[0] = (Ep7HandheldFrame){raw[0], 0, 0, 0};
    stack->count = 1;
    int diverse = 0;
    for (unsigned i = 1; i < count; i++) {
        Offset shift;
        int roll = 0;
        scratch->tried |= 1u << i;
        int matched = estimate_shift(geometry, raw[0], raw[i], scratch, &shift);
        if (matched) {
            shift = refine_quarters(geometry, raw[0], raw[i], scratch, shift, 0, ANCHORS);
        } else if (local_alignment(geometry, raw[0], raw[i], scratch, &shift, &roll)) {
            matched = 1;
            scratch->local_fit |= 1u << i;
        }
        if (matched) {
            scratch->matched |= 1u << i;
            if (has_phase(geometry, shift, roll)) {
                scratch->phase_diverse |= 1u << i;
                diverse = 1;
            }
            if (stack->count < EP7_HANDHELD_MAX_FRAMES)
                stack->frames[stack->count++] = (Ep7HandheldFrame){raw[i], shift.x, shift.y, roll};
            else if (diverse)
                stack->frames[stack->count - 1] = (Ep7HandheldFrame){raw[i], shift.x, shift.y, roll};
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

typedef struct {
    int x, y;
    int vx, vy, mx, my;
    unsigned fraction, blur, correction;
} Phase;

static Phase phase_for(int x_q4, int y_q4)
{
    unsigned fx = (unsigned)x_q4 & 7u, fy = (unsigned)y_q4 & 7u;
    int sx = fx >= 4 ? -1 : 1, sy = fy >= 4 ? -1 : 1;
    unsigned wx = fx >= 4 ? 8 - fx : fx, wy = fy >= 4 ? 8 - fy : fy;
    unsigned horizontal = wx >= wy;
    unsigned major = horizontal ? wx : wy, minor = horizontal ? wy : wx;
    int diagonal = minor && 2 * minor >= major;
    int remainder = (diagonal ? (int)major : 0) - (int)minor;
    int sign = remainder >= 0 ? 1 : -1;
    return (Phase){
        bayer_floor(x_q4) + (fx >= 4 ? 2 : 0),
        bayer_floor(y_q4) + (fy >= 4 ? 2 : 0),
        major && (horizontal || diagonal) ? sx : 0,
        major && (!horizontal || diagonal) ? sy : 0,
        remainder && !horizontal ? sign * sx : 0,
        remainder && horizontal ? sign * sy : 0,
        major, (major * (8 - major) + 4) >> 3, (unsigned)(remainder * sign),
    };
}

/* Unpack each Bayer pair once per small tile. The one-pair and two-row
 * margins supply the previous/next same-colour sample for either phase. */
static void unpack_tile(uint32_t *dst, const uint8_t *raw, unsigned stride,
                        unsigned x, unsigned y, unsigned pairs, unsigned rows)
{
    const uint8_t *row = raw + y * stride;
    RawCursor start = cursor_at(row, x);
    for (unsigned r = 0; r < rows; r++, dst += TILE_PITCH) {
        RawCursor cursor = {start.bytes + r * stride, start.pair};
        for (unsigned i = 0; i < pairs; i++) {
            dst[i] = read_pair(cursor.bytes);
            advance(&cursor);
        }
    }
}

static void blend_tile(uint32_t *acc, const uint32_t *reference,
                       const uint32_t *near, const Phase *phase, unsigned rows,
                       unsigned pairs, unsigned noise_floor)
{
    unsigned fraction = phase->fraction, blur = phase->blur, correction = phase->correction;
    unsigned center = 8 - 2 * blur - correction;
    int offset = phase->vy * (2 * TILE_PITCH) + phase->vx;
    int cross = phase->my * (2 * TILE_PITCH) + phase->mx;
    for (unsigned row = 0; row < rows; row++, acc += TILE_PAIRS) {
        const uint32_t *base_row = reference + row * TILE_PITCH;
        const uint32_t *near_row = near + row * TILE_PITCH;
        const uint32_t *before = base_row - offset, *after = base_row + offset;
        const uint32_t *minor = base_row + cross, *far = near_row + offset;
        for (unsigned i = 0; i < pairs; i++) {
            uint32_t base = base_row[i], sample = near_row[i];
            uint32_t predicted = base;
            if (fraction) {
                /* Arithmetic is modulo 2^32. The weighted sum is identical
                 * to weighting each tap independently, with one multiply. */
                sample = (((sample << 3) + fraction * (far[i] - sample) + 0x00040004u) >> 3) & 0x0fff0fffu;
                predicted = (base * center + (before[i] + after[i]) * blur +
                             minor[i] * correction + 0x00040004u) >> 3;
                predicted &= 0x0fff0fffu;
            }
            unsigned tolerance = noise_floor + (((base & RAW_MAX) + (base >> 16)) >> 7);
            uint32_t limit = (tolerance << 16) | tolerance;
            uint32_t delta = 0x10001000u + sample - predicted;
            uint32_t outside = (delta + (0x6fff6fffu - limit)) |
                               ((0x8fff8fffu - limit) - delta);
            uint32_t clipping = (sample + 0x00010001u) ^ (base + 0x00010001u);
            if (!(outside & 0x80008000u) && !(clipping & 0x10001000u))
                acc[i] += delta - 0x10001000u;
        }
    }
}

static void merge_tile(const Ep7HandheldStack *stack, const Phase *phases, uint8_t *dest, unsigned stride, unsigned pitch,
                       unsigned x, unsigned y, unsigned groups, unsigned rows, unsigned noise_floor,
                       Ep7HandheldRenderScratch *scratch)
{
    uint32_t *reference = scratch->reference;
    uint32_t *candidate = scratch->candidate;
    uint32_t *acc = scratch->acc;
    unsigned pairs = groups * (GROUP_PIXELS / 2);
    const unsigned center = 2 * TILE_PITCH + 1;
    unpack_tile(reference, stack->frames[0].raw, stride, x - 2, y - 2, pairs + 2, rows + 4);
    for (unsigned row = 0; row < rows; row++)
        for (unsigned i = 0; i < pairs; i++)
            acc[row * TILE_PAIRS + i] = (reference[center + row * TILE_PITCH + i] << 2) + 0x20002000u;

    for (unsigned i = 1; i < stack->count; i++) {
        const Phase *phase = &phases[i - 1];
        unsigned before_x = phase->vx < 0, before_y = phase->vy < 0 ? 2 : 0;
        unpack_tile(candidate, stack->frames[i].raw, stride, x + phase->x - 2 * before_x,
                    y + phase->y - before_y, pairs + !!phase->vx, rows + 2 * !!phase->vy);
        blend_tile(acc, reference + center, candidate + before_y * TILE_PITCH + before_x,
                   phase, rows, pairs, noise_floor);
    }

    unsigned first = x / GROUP_PIXELS * GROUP_BYTES;
    const uint8_t *ref = stack->frames[0].raw + y * stride + first;
    for (unsigned row = 0; row < rows; row++, dest += pitch, ref += stride) {
        const uint32_t *values = acc + row * TILE_PAIRS;
        for (unsigned group = 0; group < groups; group++) {
            uint8_t *packed = dest + group * GROUP_BYTES;
            for (unsigned pair = 0; pair < GROUP_PIXELS / 2; pair++) {
                uint32_t value = *values++;
                /* The two lanes are biased so the signed residuals can be
                 * accumulated together without borrowing across channels. */
                int low = ((int)(value & 0xffff) - 8192 + 2) >> 2;
                int high = ((int)(value >> 16) - 8192 + 2) >> 2;
                write_pair(packed + pair * PAIR_BYTES, clamp_raw(low), clamp_raw(high));
            }
            packed[15] = ref[group * GROUP_BYTES + 15];
        }
    }
}

static int separate_buffers(const void *a, const void *b, unsigned length)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return (x > y ? x - y : y - x) >= length;
}

static int render_window(const Ep7HandheldGeometry *geometry,
                                    const Ep7HandheldStack *stack, uint8_t *output,
                                    unsigned first, unsigned last, unsigned noise_floor,
                                    Ep7HandheldRenderScratch *scratch,
                                    unsigned start_byte, unsigned pitch)
{
    if (!valid_geometry(geometry) || !stack || !output || !scratch || first > last || last > geometry->height ||
        stack->count < 1 || stack->count > EP7_HANDHELD_MAX_FRAMES || noise_floor > RAW_MAX)
        return 0;

    unsigned stride = row_bytes(geometry);
    if (!pitch)
        pitch = stride;
    int rotating = 0;
    int center_x = (int)(geometry->left + geometry->right) / 2;
    int center_y = (int)(geometry->top + geometry->bottom) / 2;
    int left = (int)geometry->left + 2, top = (int)geometry->top + 2;
    int right = (int)geometry->right - 2, bottom = (int)geometry->bottom - 2;
    for (unsigned i = 0; i < stack->count; i++) {
        const Ep7HandheldFrame *frame = &stack->frames[i];
        if (!frame->raw ||
            distance(frame->x_q4, 0) > 4 * LOCAL_MAX_SHIFT ||
            distance(frame->y_q4, 0) > 4 * LOCAL_MAX_SHIFT ||
            distance(frame->roll_q14, 0) > MAX_ROLL)
            return 0;
        rotating |= frame->roll_q14 != 0;
        int margin_x = 0, margin_y = 0;
        if (frame->roll_q14) {
            margin_x = (int)distance(roll_offset((int)geometry->bottom - center_y, frame->roll_q14), 0) + 1;
            margin_y = (int)distance(roll_offset((int)geometry->right - center_x, frame->roll_q14), 0) + 1;
        }
        int frame_left = (int)geometry->left - bayer_floor(frame->x_q4 - margin_x);
        int frame_right = (int)geometry->right - bayer_floor(frame->x_q4 + margin_x) -
                          (margin_x || frame->x_q4 % 8 != 0) * 2;
        int frame_top = (int)geometry->top - bayer_floor(frame->y_q4 - margin_y);
        int frame_bottom = (int)geometry->bottom - bayer_floor(frame->y_q4 + margin_y) -
                           (margin_y || frame->y_q4 % 8 != 0) * 2;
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
    unsigned aligned_right = right > left ? (unsigned)right / GROUP_PIXELS * GROUP_PIXELS : aligned_left;
    Phase phases[EP7_HANDHELD_MAX_FRAMES - 1];
    for (unsigned i = 1; i < stack->count; i++)
        phases[i - 1] = phase_for(stack->frames[i].x_q4, stack->frames[i].y_q4);

    unsigned active_first = first > (unsigned)top ? first : (unsigned)top;
    unsigned active_last = last < (unsigned)bottom ? last : (unsigned)bottom;
    if (stack->count == 1 || aligned_left >= aligned_right || top >= bottom || active_first >= active_last)
        active_first = active_last = last;
    const uint8_t *reference = stack->frames[0].raw;
    for (unsigned row = first; row < last; row++) {
        uint8_t *dest = output + (row - first) * pitch;
        const uint8_t *source = reference + row * stride + start_byte;
        if (row < active_first || row >= active_last) {
            copy_bytes(dest, source, pitch);
        } else {
            unsigned left_byte = aligned_left / GROUP_PIXELS * GROUP_BYTES - start_byte;
            unsigned right_byte = aligned_right / GROUP_PIXELS * GROUP_BYTES - start_byte;
            copy_bytes(dest, source, left_byte);
            copy_bytes(dest + right_byte, source + right_byte, pitch - right_byte);
        }
    }
    unsigned tile_groups = rotating ? TILE_GROUPS / 2 : TILE_GROUPS;
    for (unsigned y = active_first; y < active_last; y += TILE_ROWS) {
        unsigned rows = active_last - y < TILE_ROWS ? active_last - y : TILE_ROWS;
        uint8_t *dest = output + (y - first) * pitch + (aligned_left / GROUP_PIXELS * GROUP_BYTES - start_byte);
        for (unsigned x = aligned_left; x < aligned_right; x += tile_groups * GROUP_PIXELS) {
            unsigned groups = (aligned_right - x) / GROUP_PIXELS;
            if (groups > tile_groups)
                groups = tile_groups;
            if (rotating) {
                int tx = (int)(x + groups * GROUP_PIXELS / 2) - center_x;
                int ty = (int)(y + rows / 2) - center_y;
                for (unsigned i = 1; i < stack->count; i++) {
                    const Ep7HandheldFrame *f = &stack->frames[i];
                    phases[i - 1] = phase_for(f->x_q4 - roll_offset(ty, f->roll_q14),
                                              f->y_q4 + roll_offset(tx, f->roll_q14));
                }
            }
            merge_tile(stack, phases, dest, stride, pitch, x, y, groups, rows, noise_floor, scratch);
            dest += groups * GROUP_BYTES;
        }
    }
    return 1;
}


int ep7_handheld_render_rows_scratch(const Ep7HandheldGeometry *geometry,
                                     const Ep7HandheldStack *stack, uint8_t *output,
                                     unsigned first, unsigned last, unsigned noise_floor,
                                     Ep7HandheldRenderScratch *scratch)
{
    return render_window(geometry, stack, output, first, last, noise_floor, scratch, 0, 0);
}

const Ep7HandheldGeometry ep7_tele_geometry = {
    5200, 3904, TELE_LEFT, TELE_TOP, TELE_LEFT + TELE_WIDTH, TELE_TOP + TELE_ROWS
};

int ep7_handheld_tele_rows(const Ep7HandheldStack *stack, uint8_t *strip,
                           unsigned first, void *scratch)
{
    if (!stack || stack->count != 3 || first % TILE_ROWS || first > TELE_ROWS - TILE_ROWS)
        return 0;
    return render_window(&ep7_tele_geometry, stack, strip, TELE_TOP + first,
                         TELE_TOP + first + TILE_ROWS, 22, scratch, TELE_BYTE_OFFSET, TELE_PITCH);
}

int ep7_handheld_render_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor)
{
    Ep7HandheldRenderScratch scratch;
    return ep7_handheld_render_rows_scratch(geometry, stack, output, first, last, noise_floor, &scratch);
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
