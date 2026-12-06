/* SPDX-License-Identifier: Apache-2.0
 * E-P7 1.1 record integration. Job grouping, frame ownership and file callbacks
 * adapted from Caduceus high_res (Copyright 2026 cakelesscoder), see NOTICE.
 */
#include "stack.h"

#define REG16(address) (*(volatile uint16_t *)(address))
#define REG32(address) (*(volatile uint32_t *)(address))

enum {
    BURST_FRAMES = 8,
    FIRST_GROUP_FRAME = 0x4f01,
    FRAME_TABLE_ENTRIES = 26,
    FRAME_TABLE_STRIDE = 24,
    FRAME_RAW_BUFFER = 1,
    FRAME_EXIF_BUFFER = 4,
    GROUP_POLL_TICKS = 25,
    GROUP_POLL_COUNT = 80,
    JOB_EXIF = 28,
    JOB_FIRST_HANDLE = 56,
    JOB_FILE_BUFFER = 136,
    JOB_MODE = 194,
    JOB_MULTI_COUNT = 236,
    JOB_KIND = 280,
    RECORD_KINDS = 3,
    CAPTURE_FORMAT = 23920,
    CAPTURE_RAW_ONLY = 2,
    MODE_NORMAL = 0x1001,
    MODE_HOLD_FRAMES = 0x100c,
    RAW_BASE = 0xb0000000u,
    RAW_BYTES = 0x1efa000u,
    RAW_WIDTH = 5200,
    RAW_HEIGHT = 3904,
    MAX_HEADER = 2072576,
    PATH_BYTES = 64,
    ATT_PIXSHIFT = 0x4000,
};

#define FRAME_TABLE 0x6223d178u
#define CANCEL_TABLE 0xa26a0804u
#define SEQUENCE_ATTRIBUTES 0x61facd64u
#define REC_IMAGE_MBX 0x60040d70u
#define DCF_NODES 0xa2787078u

/* CPU addresses for uncached camera RAM. The compression worker sees the
 * same buffers on the image bus. Slots remain owned by the record task. */
static const Ep7HandheldGeometry geometry = {RAW_WIDTH, RAW_HEIGHT, 16, 16, 5184, 3888};
static Ep7HandheldScratch scratch;

typedef struct {
    uint32_t source, destination, bytes;
    uint16_t width, height, bits;
    uint16_t work[17];
} Compression;

typedef struct {
    unsigned length;
    unsigned byte_count_value;
} OrfHeader;

volatile uint32_t ep7hr_capture_owner;
volatile uint32_t ep7hr_writing;
static volatile unsigned frames_started;
static volatile unsigned record_claimed;
static volatile uintptr_t record_job;
static volatile uintptr_t reference_file;
static volatile uintptr_t open_request;
static volatile unsigned path_ready;
static volatile unsigned reference_close;
static char reference_path[PATH_BYTES];
static uint32_t frame_ids[BURST_FRAMES];

extern volatile uint32_t ep7rec_status;
enum {
    REC_MERGE = 15,
    REC_SAVED,
    REC_NO_MATCH,
    REC_SAVE_FAILED,
    REC_BURST_REQUESTED,
    REC_GROUP_INCOMPLETE,
    REC_GROUPED,
    REC_BAD_HEADER,
    REC_RAW_TIMEOUT,
    REC_PATH_UNAVAILABLE,
    REC_BAD_RECORD_KIND,
    REC_NO_HEADER_MEMORY,
};

void ep7hr_delay(unsigned ms);
uint8_t *ep7hr_pool_get(unsigned bytes);
void ep7hr_pool_put(uint8_t *buffer);
int ep7hr_queue_status(unsigned mailbox, void *result);
int ep7hr_compress_start(Compression *request);
int ep7hr_compress_wait(Compression *request, unsigned ms);
void ep7hr_dcf_path(uintptr_t node, char *dest);
void *ep7hr_open(const char *path, const char *mode);
int ep7hr_close(void *file);
unsigned ep7hr_write(void *file, const uint8_t *source, unsigned bytes);
void ep7hr_progress(unsigned filled);
void ep7hr_progress_clear(void);

int ep7hr_arm(uint32_t owner)
{
    if (ep7hr_capture_owner || record_job || ep7hr_writing)
        return 0;
    frames_started = 0;
    record_claimed = 0;
    ep7hr_capture_owner = owner;
    return 1;
}

void ep7hr_disarm(uint32_t owner)
{
    if (ep7hr_capture_owner == owner)
        ep7hr_capture_owner = 0;
}

void ep7hr_frame_start(void)
{
    if (!ep7hr_capture_owner || frames_started >= BURST_FRAMES)
        return;
    if (++frames_started == BURST_FRAMES) {
        REG32(SEQUENCE_ATTRIBUTES) &= ~ATT_PIXSHIFT;
        if (ep7rec_status < REC_MERGE)
            ep7rec_status = REC_BURST_REQUESTED;
    }
}

void ep7hr_file_request(unsigned code, uintptr_t params)
{
    /* Only observe the native reference file while the grouped job owns it. */
    if (!record_job)
        return;
    if (path_ready) {
        if (code == 0x33)
            reference_close = 1;
        return;
    }
    uintptr_t old_request = open_request;
    open_request = code == 0x32 ? params : 0;
    if (!old_request)
        return;
    uintptr_t node = REG32(old_request + 24);
    if (node < DCF_NODES || node - DCF_NODES >= 4096 || (node & 3) || REG32(node + 8) < 0x60000000u)
        return;

    ep7hr_dcf_path(node, reference_path);
    if (reference_path[0] != 'C' || reference_path[1] != ':' || reference_path[2] != '\\' ||
        reference_path[3] != 'D' || reference_path[4] != 'C' || reference_path[5] != 'I' ||
        reference_path[6] != 'M' || reference_path[7] != '\\')
        return;
    unsigned n = 8;
    while (n < PATH_BYTES && reference_path[n])
        n++;
    if (n >= 21 && n < PATH_BYTES && reference_path[n - 13] == '\\' &&
        reference_path[n - 4] == '.' && reference_path[n - 3] == 'O' &&
        reference_path[n - 2] == 'R' && reference_path[n - 1] == 'F') {
        path_ready = n - 12;
        if (code == 0x33)
            reference_close = 1;
    }
}

static uint32_t read_le(const uint8_t *p, unsigned count)
{
    uint32_t result = 0;
    for (unsigned i = count; i;)
        result = (result << 8) | p[--i];
    return result;
}

static OrfHeader read_header(const uint8_t *raw_file)
{
    OrfHeader header = {0, 0};
    if (!raw_file || read_le(raw_file, 4) != 0x4f524949u || read_le(raw_file + 4, 4) != 8)
        return header;
    unsigned count = read_le(raw_file + 8, 2);
    if (count == 0 || count > 128)
        return header;
    unsigned width = 0, height = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned entry = 10 + i * 12;
        const uint8_t *p = raw_file + entry;
        unsigned tag = read_le(p, 2), type = read_le(p + 2, 2);
        if (read_le(p + 4, 4) != 1 || (type != 3 && type != 4))
            continue;
        unsigned value = read_le(p + 8, type == 3 ? 2 : 4);
        switch (tag) {
        case 256:
            width = value;
            break;
        case 257:
            height = value;
            break;
        case 273:
            header.length = value;
            break;
        case 279:
            header.byte_count_value = type == 4 ? entry + 8 : 0;
            break;
        }
    }
    if (width != RAW_WIDTH || height != RAW_HEIGHT || header.length < 14 + 12 * count ||
        header.length > MAX_HEADER || !header.byte_count_value)
        header.length = 0;
    return header;
}

static unsigned frame_group(unsigned id)
{
    uintptr_t frame = FRAME_TABLE + id * FRAME_TABLE_STRIDE;
    unsigned required = FRAME_RAW_BUFFER | FRAME_EXIF_BUFFER;
    /* The native manager publishes these bits after storing the pointers.
     * Bit 1 is the independent auxiliary allocation from group 0x3200. */
    return (REG16(frame) & required) == required ? REG16(frame + 2) : 0;
}

static int record_group_still_owned(void)
{
    /* The reference has already gone through the native save. All other
     * slots must still belong to this burst before any buffer is reused. */
    for (unsigned i = 1; i < BURST_FRAMES; i++)
        if (frame_group(frame_ids[i]) != FIRST_GROUP_FRAME + i)
            return 0;
    return 1;
}

static int wait_for_raw_jobs(void)
{
    /* The first job and the current job are out of the mailbox. The remaining
     * six are enqueued after each RAW buffer's in-place correction. */
    uint32_t mailbox[3];
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        if (!ep7hr_queue_status(REG16(REC_IMAGE_MBX), mailbox) && mailbox[1] >= BURST_FRAMES - 2)
            return 1;
        ep7hr_delay(50);
    }
    return 0;
}

static int output_path(char path[PATH_BYTES])
{
    for (unsigned attempt = 0; attempt < 100 && !reference_close; attempt++)
        ep7hr_delay(50);
    unsigned prefix = path_ready;
    if (!reference_close || !prefix)
        return 0;
    for (unsigned i = 0; i < PATH_BYTES; i++)
        path[i] = reference_path[i];
    path[prefix] = path[prefix] == 'H' ? 'M' : 'H';

    /* FILECLBK saw the close request. Let it finish the reference file. */
    ep7hr_delay(300);
    void *existing = ep7hr_open(path, "r");
    if (!existing)
        return 1;
    ep7hr_close(existing);
    return 0;
}

static unsigned merge_burst(const uint8_t *reference, uint8_t kind)
{
    OrfHeader header = read_header(reference);
    if (!header.length)
        return REC_BAD_HEADER;
    /* The stock cancel lookup at 0x603e06d5 accepts Kind 0 through 2.
     * Frame handles and recording kinds index different dimensions. */
    if (kind >= RECORD_KINDS)
        return REC_BAD_RECORD_KIND;
    uint8_t *copy = ep7hr_pool_get((header.length + 3u) & ~3u);
    if (!copy)
        return REC_NO_HEADER_MEMORY;

    for (unsigned i = 0; i < header.length; i++)
        copy[i] = reference[i];
    unsigned status = REC_SAVE_FAILED;
    char path[PATH_BYTES];
    if (!wait_for_raw_jobs()) {
        status = REC_RAW_TIMEOUT;
        goto done;
    }
    if (!output_path(path)) {
        status = REC_PATH_UNAVAILABLE;
        goto done;
    }
    if (!record_group_still_owned()) {
        status = REC_GROUP_INCOMPLETE;
        goto done;
    }
    ep7hr_progress(32);

    /* This task is still executing the next save job. All other jobs are
     * pinned by the group until it resumes. Reuse the last slot as output. */
    const uint8_t *inputs[BURST_FRAMES - 1];
    for (unsigned i = 0; i < BURST_FRAMES - 1; i++)
        inputs[i] = (const uint8_t *)(RAW_BASE + i * RAW_BYTES);
    uint8_t *output = (uint8_t *)(RAW_BASE + (BURST_FRAMES - 1) * RAW_BYTES);
    Ep7HandheldStack stack;
    unsigned accepted = ep7_handheld_prepare(&geometry, inputs, BURST_FRAMES - 1, &scratch, &stack);
    if (accepted < 2) {
        status = REC_NO_MATCH;
        goto done;
    }
    ep7hr_progress(52);

    /* Use the record task's own cancel records. These suppress saves of the
     * slots about to be reused and will be cleared by stock job completion. */
    for (unsigned i = 1; i < BURST_FRAMES; i++)
        REG32(CANCEL_TABLE + kind * 216u + frame_ids[i] * 8u) = 1;

    for (unsigned first = 0; first < RAW_HEIGHT; first += 128) {
        unsigned last = first + 128 < RAW_HEIGHT ? first + 128 : RAW_HEIGHT;
        if (!ep7_handheld_merge_rows(&geometry, &stack, output, first, last, 22))
            goto done;
        ep7hr_progress(52 + 236 * last / RAW_HEIGHT);
        ep7hr_delay(1);
    }

    /* Compressor writes to the now unused second slot and has a contiguous
     * spare slot if a pathological input encodes larger than its Bayer data. */
    Compression req = {(uint32_t)(uintptr_t)output, RAW_BASE + RAW_BYTES, RAW_BYTES,
                       RAW_WIDTH, RAW_HEIGHT, 12, {0}};
    if (ep7hr_compress_start(&req) || ep7hr_compress_wait(&req, 10000) ||
        !req.bytes || req.bytes > 2u * RAW_BYTES)
        goto done;
    unsigned size = req.bytes;
    ep7hr_progress(304);
    for (unsigned i = 0; i < 4; i++) {
        copy[header.byte_count_value + i] = (uint8_t)size;
        size >>= 8;
    }

    void *file = ep7hr_open(path, "wd");
    if (!file)
        file = ep7hr_open(path, "w");
    if (file) {
        int complete = ep7hr_write(file, copy, header.length) == 1 &&
                       ep7hr_write(file, (const uint8_t *)req.destination, req.bytes) == 1;
        if (!ep7hr_close(file) && complete) {
            ep7hr_progress(320);
            status = REC_SAVED;
        }
    }
done:
    ep7hr_pool_put(copy);
    return status;
}

void ep7hr_image_setup(uintptr_t context)
{
    if (context && context == record_job && REG16(context + JOB_MULTI_COUNT) == BURST_FRAMES)
        reference_file = REG32(context + JOB_FILE_BUFFER);
}

static int collect_frame_ids(void)
{
    unsigned found = 0;
    for (unsigned id = 1; id < FRAME_TABLE_ENTRIES; id++) {
        unsigned group = frame_group(id);
        if (group < FIRST_GROUP_FRAME || group >= FIRST_GROUP_FRAME + BURST_FRAMES)
            continue;
        unsigned i = group - FIRST_GROUP_FRAME;
        if (found & (1u << i))
            return 0;
        frame_ids[i] = id;
        found |= 1u << i;
    }
    return found == (1u << BURST_FRAMES) - 1;
}

static int wait_for_frame_group(unsigned first_handle)
{
    /* REC_IMAGE can receive the first job while the take proxy is still
     * publishing the remaining handles. Yield to it before latching them. */
    for (unsigned attempt = 0; ; attempt++) {
        if (collect_frame_ids() && frame_ids[0] == first_handle)
            return 1;
        if (attempt == GROUP_POLL_COUNT || frame_group(first_handle) != FIRST_GROUP_FRAME)
            return 0;
        ep7hr_delay(GROUP_POLL_TICKS);
    }
}

static void finish_job(uintptr_t context, uint8_t kind)
{
    if (REG16(context + JOB_MODE) == MODE_HOLD_FRAMES && REG16(context + JOB_MULTI_COUNT) == BURST_FRAMES) {
        REG16(context + JOB_MODE) = MODE_NORMAL;
        REG16(context + JOB_MULTI_COUNT) = 0;
        for (unsigned i = 1; i < BURST_FRAMES; i++)
            REG32(context + JOB_FIRST_HANDLE + i * 4u) = 0;
    }
    ep7hr_writing = 1;
    ep7rec_status = REC_MERGE;
    ep7hr_progress(8);
    ep7rec_status = merge_burst((const uint8_t *)reference_file, kind);
    ep7hr_progress_clear();
    ep7hr_writing = 0;
    reference_file = 0;
    record_job = 0;
}

void ep7hr_record_setup(uintptr_t context)
{
    if (context && context == record_job)
        finish_job(context, *(const uint8_t *)(context + JOB_KIND));
}

void ep7hr_job_setup(uintptr_t context, uintptr_t capture)
{
    if (!context || !capture || REG16(context + JOB_MODE) != MODE_NORMAL)
        return;

    unsigned handle = REG32(context + JOB_FIRST_HANDLE);
    uintptr_t previous = record_job;
    if (previous) {
        /* The RAW queue can reuse the previous job's storage. Identify the
         * next job by its frame handle, even when it is out of slot order. */
        for (unsigned i = 1; i < BURST_FRAMES; i++) {
            if (handle == frame_ids[i]) {
                finish_job(previous, *(const uint8_t *)(context + JOB_KIND));
                break;
            }
        }
        return;
    }
    if ((!ep7hr_capture_owner && !frames_started) || record_claimed ||
        REG32(context + JOB_EXIF) != capture || REG16(context + JOB_MULTI_COUNT) ||
        REG16(capture + CAPTURE_FORMAT) != CAPTURE_RAW_ONLY ||
        handle == 0 || handle >= FRAME_TABLE_ENTRIES)
        return;
    /* The native High Res take kind is separate from the actual RAW format.
     * Use the first allocated group frame to identify our reference job. */
    if (frame_group(handle) != FIRST_GROUP_FRAME)
        return;
    record_claimed = 1;
    ep7hr_writing = 1;
    ep7hr_progress(8);
    if (!wait_for_frame_group(handle)) {
        ep7rec_status = REC_GROUP_INCOMPLETE;
        ep7hr_progress_clear();
        ep7hr_writing = 0;
        return;
    }

    for (unsigned i = 1; i < BURST_FRAMES; i++)
        REG32(context + JOB_FIRST_HANDLE + i * 4u) = frame_ids[i];
    REG16(context + JOB_MULTI_COUNT) = BURST_FRAMES;
    REG16(context + JOB_MODE) = MODE_HOLD_FRAMES;
    reference_file = 0;
    open_request = 0;
    path_ready = 0;
    reference_close = 0;
    ep7rec_status = REC_GROUPED;
    record_job = context;
    ep7hr_writing = 0;
}
