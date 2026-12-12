/* E-P7 build 1100, native still ORF writer only. Never compact the shared
 * sensor buffer in place: the preview and JPEG may still need it. */
#include <stdint.h>

typedef struct {
    uint8_t *input, *output;
    uint32_t capacity;
    uint16_t width, height;
    uint8_t bits, flags;
} RawRequest;

/* Private to one invocation of 603f0d82. See camera.s for the frame. */
typedef struct {
    uint8_t *pool;
    uint16_t width, height, packed_width, left_extra;
} RawCrop;
_Static_assert(sizeof(RawCrop) <= 16, "ORF call frame");

#define U16(p, off) (*(uint16_t *)((p) + (off)))
#define U32(p, off) (*(uint32_t *)((p) + (off)))

uint8_t *ep7hr_pool_get(unsigned bytes);
void ep7hr_delay(unsigned ms);
void ep7crop_copy(uint8_t *out, const uint8_t *in, unsigned bytes);
void ep7crop_serialize(uint8_t *capture, uint8_t *output);

/* Use the same large still dimensions as 603f0a04/18, independent of
 * JPEG L/M/S. The linker recipe checks all nine native rows. */
#define ASPECT_WIDTH  ((const uint16_t *)0x6053de1cu)
#define ASPECT_HEIGHT ((const uint16_t *)0x6053dfccu)

void ep7crop_prepare(RawCrop *crop, RawRequest *r, const uint8_t *job)
{
    const uint8_t *cap = *(const uint8_t *const *)(job + 28);
    if (!cap || U16(job, 194) != 0x1001 || r->width != 5200 || r->height != 3904 ||
        r->bits != 12 || r->flags || r->capacity != 8320 * 3904 ||
        !r->input || !r->output)
        return;
    unsigned aspect = cap[24138], zoom = U16(cap, 24042);
    if (aspect < 1 || aspect > 9 ||
        (zoom != 100 && zoom != 200) || (aspect == 1 && zoom == 100))
        return;
    unsigned w = ASPECT_WIDTH[(aspect - 1) * 24] >> (zoom == 200);
    unsigned h = ASPECT_HEIGHT[(aspect - 1) * 24] >> (zoom == 200);
    /* Hardware consumes 20 pixels per 32-byte transfer. Keep the Bayer
     * phase, and describe the alignment margin separately in CropLeft. */
    unsigned left = (5184 - w) / 2;
    unsigned x = left / 20 * 20, y = (3888 - h) / 2;
    unsigned pitch = (5200 - 2 * x) / 20 * 32;
    unsigned bytes = pitch * (h + 16);
    uint8_t *src = r->input + y * 8320 + x / 20 * 32;
    if (x) {
        uint8_t *dst;
        /* At 2x the uncompressed ROI fits behind the bounded compressor
         * output. Wider, non-4:3 frames need a separate native allocation. */
        if (bytes <= r->capacity / 2)
            dst = r->output + r->capacity - bytes;
        else {
            crop->pool = ep7hr_pool_get(bytes + 31);
            if (!crop->pool)
                return;
            dst = (uint8_t *)(((uintptr_t)crop->pool + 31) & ~31u);
        }
        uintptr_t input = (uintptr_t)r->input, stage = (uintptr_t)dst;
        if (input < 0xa0000000u || input > 0xc0000000u - r->capacity ||
            stage < 0xa0000000u || stage > 0xc0000000u - bytes || (stage & 31) ||
            (stage < input + r->capacity && input < stage + bytes))
            return;
        for (unsigned i = 0; i < h + 16; ++i) {
            ep7crop_copy(dst + i * pitch, src + i * 8320, pitch);
            if ((i & 127) == 127)
                ep7hr_delay(1);
        }
        src = dst;
    }
    r->input = src;
    r->capacity = bytes; /* Also the native uncompressed fallback copy size. */
    r->width = crop->packed_width = 5200 - 2 * x;
    r->height = h + 16;
    crop->width = w;
    crop->height = h;
    crop->left_extra = left - x;
}

void ep7crop_header(const RawCrop *crop, uint8_t *cap, uint8_t *output)
{
    if (!crop->width) {
        ep7crop_serialize(cap, output);
        return;
    }
    /* The stock writer sets RowsPerStrip from r->height and StripByteCounts
     * from the completed request. Scope all other changes to serialization. */
    uint32_t width = U32(cap, 4172), height = U32(cap, 4176);
    uint32_t frame0 = U32(cap, 5204), frame1 = U32(cap, 5208);
    uint16_t left = U16(cap, 4188), mode = U16(cap, 5202);
    U32(cap, 0) = crop->packed_width;
    U32(cap, 4) = crop->height + 16;
    U32(cap, 4172) = crop->width;
    U32(cap, 4176) = crop->height;
    U16(cap, 4188) = left + crop->left_extra;
    cap[5203] = cap[5202]; /* Requested and recorded aspect now match. */
    U32(cap, 5204) = 0;
    U16(cap, 5208) = crop->width - 1;
    U16(cap, 5210) = crop->height - 1;
    ep7crop_serialize(cap, output);
    U32(cap, 0) = 5200;
    U32(cap, 4) = 3904;
    U32(cap, 4172) = width;
    U32(cap, 4176) = height;
    U16(cap, 4188) = left;
    U16(cap, 5202) = mode;
    U32(cap, 5204) = frame0;
    U32(cap, 5208) = frame1;
}
