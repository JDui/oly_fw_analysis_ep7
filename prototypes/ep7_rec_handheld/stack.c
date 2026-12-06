#include "stack.h"

enum {
    GROUP_PIXELS = 10,
    GROUP_BYTES = 16,
    PAIR_BYTES = 3,
    RAW_MAX = 4095,
    SEARCH = EP7_HANDHELD_SEARCH_CELLS,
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
    RawCursor row;
    unsigned next_row, between_pairs;
} Sampler;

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
    return ((sums & 0xffff) + (sums >> 16) + 8) >> 4;
}

static void make_patch(Ep7HandheldScratch *scratch, const uint8_t *frame,
                       unsigned stride, unsigned x, unsigned y)
{
    const uint8_t *row = frame + (y - 2 * PATCH_RADIUS) * stride;
    for (unsigned r = 0; r < EP7_HANDHELD_PATCH_SIDE; r++, row += 2 * stride) {
        RawCursor top = cursor_at(row, x - 2 * PATCH_RADIUS);
        RawCursor bottom = cursor_at(row + stride, x - 2 * PATCH_RADIUS);
        for (unsigned c = 0; c < EP7_HANDHELD_PATCH_SIDE; c++) {
            scratch->patch[r][c] = (uint16_t)luminance(read_pair(top.bytes), read_pair(bottom.bytes));
            advance(&top);
            advance(&bottom);
        }
    }
}

static void get_template(uint16_t *samples, const uint8_t *frame, unsigned stride,
                         unsigned x, unsigned y)
{
    const uint8_t *row = frame + (y - 2 * TEMPLATE_RADIUS) * stride;
    for (unsigned r = 0; r < TEMPLATE_SIDE; r++, row += 2 * TEMPLATE_STEP * stride) {
        for (unsigned c = 0; c < TEMPLATE_SIDE; c++) {
            unsigned column = x - 2 * TEMPLATE_RADIUS + 2 * TEMPLATE_STEP * c;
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
    return cost;
}

static int match_patch(Ep7HandheldScratch *scratch, const uint16_t *samples, Offset *shift)
{
    Offset best = {0, 0};
    unsigned best_cost = UINT16_MAX;
    for (int y = -SEARCH; y <= SEARCH; y++) {
        for (int x = -SEARCH; x <= SEARCH; x++) {
            unsigned cost = match_cost(scratch, samples, x * 2, y * 2);
            scratch->costs[y + SEARCH][x + SEARCH] = (uint16_t)cost;
            if (cost < best_cost) {
                best_cost = cost;
                best = (Offset){x, y};
            }
        }
    }

    /* A near-tie at a different location has no useful motion estimate. */
    for (int y = -SEARCH; y <= SEARCH; y++) {
        for (int x = -SEARCH; x <= SEARCH; x++) {
            if ((distance(x, best.x) >= 2 || distance(y, best.y) >= 2) &&
                scratch->costs[y + SEARCH][x + SEARCH] <= best_cost + 36 + best_cost / 8)
                return 0;
        }
    }

    /* Refine the 2 x 2 Bayer-cell estimate to whole sensor pixels. */
    Offset refined = {best.x * 2, best.y * 2};
    for (int y = best.y * 2 - 1; y <= best.y * 2 + 1; y++) {
        for (int x = best.x * 2 - 1; x <= best.x * 2 + 1; x++) {
            unsigned cost = match_cost(scratch, samples, x, y);
            if (cost < best_cost) {
                best_cost = cost;
                refined = (Offset){x, y};
            }
        }
    }
    if (best_cost > TEMPLATE_SAMPLES * 64 ||
        distance(refined.x, 0) >= 2 * SEARCH || distance(refined.y, 0) >= 2 * SEARCH)
        return 0;

    *shift = refined;
    return 1;
}

static int agree_on_shift(const Offset *matches, unsigned count, Offset *shift)
{
    unsigned best_support = 0, best_error = UINT16_MAX;
    for (unsigned i = 0; i < count; i++) {
        unsigned support = 0, error = 0;
        for (unsigned j = 0; j < count; j++) {
            unsigned dx = distance(matches[i].x, matches[j].x);
            unsigned dy = distance(matches[i].y, matches[j].y);
            if (dx <= 1 && dy <= 1) {
                support++;
                error += dx + dy;
            }
        }
        if (support > best_support || (support == best_support && error < best_error)) {
            best_support = support;
            best_error = error;
            *shift = matches[i];
        }
    }
    return best_support >= 4 && best_support * 2 > count;
}

static int estimate_shift(const Ep7HandheldGeometry *geometry, const uint8_t *reference,
                          const uint8_t *candidate, Ep7HandheldScratch *scratch, Offset *shift)
{
    unsigned stride = row_bytes(geometry);
    unsigned width = geometry->right - geometry->left;
    unsigned height = geometry->bottom - geometry->top;
    unsigned count = 0;
    uint16_t samples[TEMPLATE_SAMPLES];
    Offset matches[ANCHORS];
    for (unsigned row = 1; row <= 3; row++) {
        unsigned y = (geometry->top + height * row / 4) & ~1u;
        for (unsigned col = 1; col <= 3; col++) {
            unsigned x = (geometry->left + width * col / 4) & ~1u;
            make_patch(scratch, candidate, stride, x, y);
            get_template(samples, reference, stride, x, y);
            count += (unsigned)match_patch(scratch, samples, &matches[count]);
        }
    }
    return agree_on_shift(matches, count, shift);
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
                              Ep7HandheldScratch *scratch, Ep7HandheldStack *stack)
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
    for (unsigned i = 1; i < count && stack->count < EP7_HANDHELD_MAX_FRAMES; i++) {
        Offset shift;
        if (estimate_shift(geometry, raw[0], raw[i], scratch, &shift))
            stack->frames[stack->count++] = (Ep7HandheldFrame){raw[i], shift.x, shift.y};
    }
    return stack->count;
}

static inline uint32_t aligned_pair(Sampler *sampler)
{
    const uint8_t *before = sampler->row.bytes;
    uint32_t pair = read_pair(before);
    advance(&sampler->row);
    const uint8_t *after = sampler->row.bytes;
    if (sampler->next_row) {
        pair += read_pair(before + sampler->next_row);
        if (sampler->between_pairs) {
            pair += read_pair(after) + read_pair(after + sampler->next_row);
            return ((pair + 0x00020002u) >> 2) & 0x0fff0fffu;
        }
    } else if (sampler->between_pairs) {
        pair += read_pair(after);
    } else {
        return pair;
    }
    return ((pair + 0x00010001u) >> 1) & 0x0fff0fffu;
}

static void copy_bytes(uint8_t *dest, const uint8_t *source, unsigned length)
{
    for (unsigned i = 0; i < length; i++)
        dest[i] = source[i];
}

static void merge_row(const Ep7HandheldStack *stack, uint8_t *dest, unsigned stride,
                      unsigned row, unsigned left, unsigned right, unsigned noise_floor)
{
    Sampler samplers[EP7_HANDHELD_MAX_FRAMES - 1];
    unsigned first_byte = left / GROUP_PIXELS * GROUP_BYTES;
    unsigned last_byte = right / GROUP_PIXELS * GROUP_BYTES;
    const uint8_t *reference = stack->frames[0].raw + row * stride;
    copy_bytes(dest, reference, first_byte);
    copy_bytes(dest + last_byte, reference + last_byte, stride - last_byte);
    for (unsigned i = 1; i < stack->count; i++) {
        const Ep7HandheldFrame *frame = &stack->frames[i];
        const uint8_t *source = frame->raw + (unsigned)((int)row + even_floor(frame->y)) * stride;
        samplers[i - 1] = (Sampler){cursor_at(source, (unsigned)((int)left + even_floor(frame->x))),
                                    odd(frame->y) * 2 * stride, odd(frame->x)};
    }

    for (unsigned group = first_byte; group < last_byte; group += GROUP_BYTES) {
        for (unsigned byte = group; byte < group + GROUP_BYTES - 1; byte += PAIR_BYTES) {
            uint32_t base = read_pair(reference + byte);
            unsigned low = base & RAW_MAX, high = base >> 16;
            unsigned tolerance = noise_floor + ((low + high) >> 7);
            uint32_t sum = base;
            unsigned count = 1;
            for (unsigned i = 0; i < stack->count - 1; i++) {
                uint32_t sample = aligned_pair(&samplers[i]);
                unsigned a = sample & RAW_MAX, b = sample >> 16;
                if ((a == RAW_MAX) == (low == RAW_MAX) && (b == RAW_MAX) == (high == RAW_MAX) &&
                    distance((int)a, (int)low) <= tolerance && distance((int)b, (int)high) <= tolerance) {
                    sum += sample;
                    count++;
                }
            }
            write_pair(dest + byte, ((sum & 0xffffu) + count / 2) / count, ((sum >> 16) + count / 2) / count);
        }
        dest[group + GROUP_BYTES - 1] = reference[group + GROUP_BYTES - 1];
    }
}

static int separate_buffers(const void *a, const void *b, unsigned length)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return (x > y ? x - y : y - x) >= length;
}

int ep7_handheld_merge_rows(const Ep7HandheldGeometry *geometry,
                            const Ep7HandheldStack *stack, uint8_t *output,
                            unsigned first, unsigned last, unsigned noise_floor)
{
    if (!valid_geometry(geometry) || !stack || !output || first > last || last > geometry->height ||
        stack->count < 1 || stack->count > EP7_HANDHELD_MAX_FRAMES || noise_floor > RAW_MAX)
        return 0;

    unsigned stride = row_bytes(geometry);
    int left = (int)geometry->left, top = (int)geometry->top;
    int right = (int)geometry->right, bottom = (int)geometry->bottom;
    for (unsigned i = 0; i < stack->count; i++) {
        const Ep7HandheldFrame *frame = &stack->frames[i];
        if (!frame->raw || !separate_buffers(output, frame->raw, stride * geometry->height) ||
            distance(frame->x, 0) >= 2 * SEARCH || distance(frame->y, 0) >= 2 * SEARCH)
            return 0;
        int dx = even_floor(frame->x), dy = even_floor(frame->y);
        int frame_left = (int)geometry->left - dx;
        int frame_right = (int)geometry->right - dx - (int)odd(frame->x) * 2;
        int frame_top = (int)geometry->top - dy;
        int frame_bottom = (int)geometry->bottom - dy - (int)odd(frame->y) * 2;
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
        uint8_t *dest = output + row * stride;
        if (stack->count > 1 && row >= (unsigned)top && row < (unsigned)bottom) {
            merge_row(stack, dest, stride, row, aligned_left, aligned_right, noise_floor);
        } else {
            copy_bytes(dest, stack->frames[0].raw + row * stride, stride);
        }
    }
    return 1;
}
