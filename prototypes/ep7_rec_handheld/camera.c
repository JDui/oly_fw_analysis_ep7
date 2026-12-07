/* SPDX-License-Identifier: Apache-2.0
 * E-P7 1.1 record integration. Frame ownership and native record cancellation
 * adapted from Caduceus high_res (Copyright 2026 cakelesscoder), see NOTICE.
 */
#include "stack.h"

#define REG16(address) (*(volatile uint16_t *)(address))
#define REG32(address) (*(volatile uint32_t *)(address))

enum {
    BURST_FRAMES = EP7HR_BURST_FRAMES,
    FIRST_GROUP_FRAME = 0x4f01,
    FRAME_TABLE_ENTRIES = 26,
    FRAME_TABLE_STRIDE = 24,
    FRAME_RAW_BUFFER = 1,
    FRAME_EXIF_BUFFER = 4,
    GROUP_POLL_TICKS = 25,
    GROUP_POLL_COUNT = 80,
    JOB_EXIF = 28,
    JOB_FIRST_HANDLE = 56,
    JOB_MODE = 194,
    JOB_MULTI_COUNT = 236,
    JOB_KIND = 280,
    RECORD_KINDS = 3,
    MODE_NORMAL = 0x1001,
    RAW_BASE = 0xb0000000u,
    RAW_BYTES = 0x1efa000u,
    RAW_WIDTH = 5200,
    RAW_HEIGHT = 3904,
    ATT_PIXSHIFT = 0x4000,
};

#define FRAME_TABLE 0x6223d178u
#define CANCEL_TABLE 0xa26a0804u
#define SEQUENCE_ATTRIBUTES 0x61facd64u
#define REC_IMAGE_MBX 0x60040d70u

/* CPU addresses for uncached camera RAM. The compression worker sees the
 * same buffers on the image bus. Slots remain owned by the record task. */
static const Ep7HandheldGeometry geometry = {RAW_WIDTH, RAW_HEIGHT, 16, 16, 5184, 3888};
static Ep7HandheldScratch scratch;

volatile uint32_t ep7hr_capture_owner;
volatile uint32_t ep7hr_writing;
static volatile unsigned frames_started;
static volatile unsigned record_claimed;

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
    REC_NATIVE_HANDOFF,
};

void ep7hr_delay(unsigned ms);
uint8_t *ep7hr_pool_get(unsigned bytes);
void ep7hr_pool_put(uint8_t *buffer);
int ep7hr_queue_status(unsigned mailbox, void *result);
void ep7hr_progress(unsigned filled);
void ep7hr_progress_clear(void);

static unsigned frame_group(unsigned id)
{
    uintptr_t frame = FRAME_TABLE + id * FRAME_TABLE_STRIDE;
    unsigned required = FRAME_RAW_BUFFER | FRAME_EXIF_BUFFER;
    /* The native manager publishes these bits after storing the pointers.
     * Bit 1 is the independent auxiliary allocation from group 0x3200. */
    return (REG16(frame) & required) == required ? REG16(frame + 2) : 0;
}

/* Standby can drop the shooting owner before the recording task runs. Keep
 * review suppressed only while the first handle still belongs to this take. */
int ep7hr_pending_record(void)
{
    if (record_claimed || frames_started != BURST_FRAMES)
        return 0;
    for (unsigned id = 1; id < FRAME_TABLE_ENTRIES; id++)
        if (frame_group(id) == FIRST_GROUP_FRAME)
            return 1;
    return 0;
}

int ep7hr_arm(uint32_t owner)
{
    if (ep7hr_capture_owner || ep7hr_writing || ep7hr_pending_record())
        return 0;
    frames_started = 0;
    record_claimed = 0;
    ep7hr_capture_owner = owner;
    return 1;
}

void ep7hr_disarm(uint32_t owner)
{
    if (ep7hr_capture_owner == owner) {
        ep7hr_capture_owner = 0;
        if (!record_claimed && frames_started == BURST_FRAMES && !ep7hr_pending_record())
            ep7hr_progress_clear();
    }
}

void ep7hr_frame_start(void)
{
    if (!ep7hr_capture_owner || frames_started >= BURST_FRAMES)
        return;
    if (++frames_started == BURST_FRAMES) {
        REG32(SEQUENCE_ATTRIBUTES) &= ~ATT_PIXSHIFT;
        if (!record_claimed)
            ep7hr_progress(8);
        if (ep7rec_status < REC_MERGE)
            ep7rec_status = REC_BURST_REQUESTED;
    }
}

static int record_group_still_owned(void)
{
    /* The record worker is still inside the first job. Every slot must belong
     * to our burst before a cancel flag or any pixel is written. */
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        if (frame_group(frame_ids[i]) != FIRST_GROUP_FRAME + i)
            return 0;
    return 1;
}

static int wait_for_raw_jobs(void)
{
    /* Only the first job is out of the mailbox. The remaining jobs
     * are enqueued after each RAW buffer's in-place correction. */
    uint32_t mailbox[3];
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        if (!ep7hr_queue_status(REG16(REC_IMAGE_MBX), mailbox) && mailbox[1] >= BURST_FRAMES - 1)
            return 1;
        ep7hr_delay(50);
    }
    return 0;
}

static int candidate_done(unsigned index)
{
    ep7hr_progress(32 + 3 * index);
    ep7hr_delay(1);
    return record_group_still_owned();
}

enum { STRIP_ROWS = 4, STRIDE = RAW_BYTES / RAW_HEIGHT, SWEEP_BYTES = 16384, CACHE_ALIAS_DELTA = 0x40000000 };

/* Same 16 KiB sequential cache eviction as the E-P7 High Res worker.
 * Sweep dedicated pool storage so eviction never touches a released frame.
 * Captured samples use read-only cached aliases. Native output stays uncached. */
void ep7hr_sweep(const volatile uint32_t *storage)
{
    for (unsigned i = 0; i < SWEEP_BYTES / sizeof(*storage); i++)
        (void)storage[i];
}

/* Overwrite the fourth exposure only after reading every source row for this
 * strip. Its two vertical taps are both at/above, or both at/below, the
 * destination row. Traversing toward the unread source protects the halo. */
unsigned ep7hr_merge_stripe(const Ep7HandheldStack *stack, uint8_t *strip,
                              unsigned done, unsigned end, int reverse)
{
    uint8_t *output = (uint8_t *)(RAW_BASE + (BURST_FRAMES - 1) * RAW_BYTES);
    for (; done < end; done += STRIP_ROWS) {
        unsigned first = reverse ? RAW_HEIGHT - done - STRIP_ROWS : done;
        if (!record_group_still_owned())
            return REC_GROUP_INCOMPLETE;
        if (!ep7_handheld_render_rows(&geometry, stack, strip, first, first + STRIP_ROWS, 22))
            return REC_SAVE_FAILED;
        /* Both the pool and native frame slots are word aligned. */
        uint32_t *dest = (uint32_t *)(output + first * STRIDE);
        const uint32_t *source = (const uint32_t *)strip;
        for (unsigned i = 0; i < STRIP_ROWS * STRIDE / sizeof(*dest); i += 4) {
            dest[i] = source[i];
            dest[i + 1] = source[i + 1];
            dest[i + 2] = source[i + 2];
            dest[i + 3] = source[i + 3];
        }
        ep7hr_delay(1);
    }
    return 0;
}

static unsigned reconstruct(const Ep7HandheldStack *stack, uint8_t *strip)
{
    /* All three inputs passed registration, in input order. */
    int reverse = stack->frames[2].y_q4 < 0;
    for (unsigned done = 0; done < RAW_HEIGHT; done += 128) {
        unsigned end = done + 128 < RAW_HEIGHT ? done + 128 : RAW_HEIGHT;
        unsigned failure = ep7hr_merge_stripe(stack, strip, done, end, reverse);
        if (failure)
            return failure;
        ep7hr_progress(52 + 236 * end / RAW_HEIGHT);
    }
    return record_group_still_owned() ? REC_NATIVE_HANDOFF : REC_GROUP_INCOMPLETE;
}

static unsigned merge_burst(uint8_t kind)
{
    if (kind >= RECORD_KINDS)
        return REC_BAD_RECORD_KIND;
    if (!wait_for_raw_jobs())
        return REC_RAW_TIMEOUT;
    if (!record_group_still_owned())
        return REC_GROUP_INCOMPLETE;
    volatile uint32_t *cancel = (volatile uint32_t *)(CANCEL_TABLE + kind * 216u);
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        if (cancel[frame_ids[i] * 2])
            return REC_GROUP_INCOMPLETE;
    /* All corrected inputs are queued behind this job. Retire every source
     * through the native cancellation path, releasing only a finished result. */
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        cancel[frame_ids[i] * 2] = 1;
    ep7hr_progress(32);
    uint8_t *strip = ep7hr_pool_get(STRIP_ROWS * STRIDE + SWEEP_BYTES);
    if (!strip)
        return REC_NO_HEADER_MEMORY;
    uintptr_t alias = 0;
    if ((uintptr_t)strip >= 0xa0000000u && (uintptr_t)strip <= 0xc0000000u - STRIP_ROWS * STRIDE - SWEEP_BYTES) {
        alias = CACHE_ALIAS_DELTA;
        ep7hr_sweep((const volatile uint32_t *)((uintptr_t)strip + STRIP_ROWS * STRIDE - alias));
    }
    const uint8_t *inputs[BURST_FRAMES - 1];
    for (unsigned i = 1; i < BURST_FRAMES; i++)
        inputs[i - 1] = (const uint8_t *)(RAW_BASE + i * RAW_BYTES - alias);
    Ep7HandheldStack stack;
    unsigned status = REC_NO_MATCH;
    if (ep7_handheld_prepare(&geometry, inputs, BURST_FRAMES - 1, &scratch, &stack, candidate_done) != 3) {
        status = record_group_still_owned() ? REC_NO_MATCH : REC_GROUP_INCOMPLETE;
        goto done;
    }
    status = REC_GROUP_INCOMPLETE;
    if (record_group_still_owned()) {
        ep7hr_progress(52);
        status = reconstruct(&stack, (uint8_t *)((uintptr_t)strip - alias));
        if (status == REC_NATIVE_HANDOFF) {
            cancel[frame_ids[BURST_FRAMES - 1] * 2] = 0;
            ep7hr_progress(320);
        }
    }
done:
    if (alias)
        ep7hr_sweep((const volatile uint32_t *)((uintptr_t)strip + STRIP_ROWS * STRIDE - alias));
    ep7hr_pool_put(strip);
    return status;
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

void ep7hr_job_setup(uintptr_t context, uintptr_t capture)
{
    if (!context || !capture || REG16(context + JOB_MODE) != MODE_NORMAL)
        return;

    unsigned handle = REG32(context + JOB_FIRST_HANDLE);
    if ((!ep7hr_capture_owner && !frames_started) || record_claimed ||
        REG32(context + JOB_EXIF) != capture || REG16(context + JOB_MULTI_COUNT) ||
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

    ep7rec_status = REC_MERGE;
    ep7rec_status = merge_burst(*(const uint8_t *)(context + JOB_KIND));
    ep7hr_progress_clear();
    ep7hr_writing = 0;
}
