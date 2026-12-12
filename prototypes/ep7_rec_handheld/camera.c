/* SPDX-License-Identifier: Apache-2.0
 * E-P7 1.1 record integration. Frame ownership and native record cancellation
 * adapted from Caduceus high_res (Copyright 2026 cakelesscoder), see NOTICE.
 */
#include "stack.h"
#include "profile.h"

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
static unsigned tele;
static Ep7HandheldScratch scratch;

volatile uint32_t ep7hr_capture_owner;
volatile uint32_t ep7hr_writing;
static volatile unsigned frames_started;
static volatile unsigned record_claimed;
static unsigned record_result;
static unsigned registration_steps;
static uintptr_t stage_output;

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
int ep7hr_dispatch(unsigned cpu, unsigned ticket);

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
    record_result = 0;
    tele = 0;
    ep7hr_capture_owner = owner;
    ep7hr_profile_arm(owner);
    return 1;
}

void ep7hr_disarm(uint32_t owner)
{
    if (ep7hr_capture_owner == owner) {
        ep7hr_capture_owner = 0;
        ep7hr_profile_mark(HR_SHOOT_IDLE);
        if (!record_claimed && frames_started == BURST_FRAMES && !ep7hr_pending_record())
            ep7hr_progress_clear();
    }
}

void ep7hr_frame_start(void)
{
    if (!ep7hr_capture_owner || frames_started >= BURST_FRAMES)
        return;
    ep7hr_profile_mark(HR_TAKE_1 + frames_started);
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
    unsigned ready = 0;
    for (unsigned attempt = 0; attempt < 500; attempt++) {
        if (!ep7hr_queue_status(REG16(REC_IMAGE_MBX), mailbox)) {
            if (mailbox[1] >= BURST_FRAMES - 1)
                return 1;
            if (mailbox[1] > ready) {
                ready = mailbox[1];
                ep7hr_progress(16 + 5 * ready);
            }
        }
        ep7hr_delay(10);
    }
    return 0;
}

static int candidate_done(unsigned index)
{
    (void)index;
    ep7hr_progress(32 + 3 * ++registration_steps);
    ep7hr_delay(1);
    return record_group_still_owned();
}

enum {
    STRIP_ROWS = 4,
    STRIDE = RAW_BYTES / RAW_HEIGHT,
    SWEEP_BYTES = 16384,
    CACHE_ALIAS_DELTA = 0x40000000,
    WORKERS = 3,
    BAND_ROWS = (RAW_HEIGHT / WORKERS / STRIP_ROWS) * STRIP_ROWS,
    TELE_BAND = TELE_ROWS / WORKERS,
};

_Static_assert(TELE_BAND * WORKERS == TELE_ROWS && TELE_BAND % STRIP_ROWS == 0, "tele band");
_Static_assert(TELE_PITCH % 16 == 0 && TELE_BYTE_OFFSET % 16 == 0, "packed copy alignment");

static unsigned row_count(void) { return tele ? TELE_ROWS : RAW_HEIGHT; }
static unsigned strip_bytes(void) { return STRIP_ROWS * (tele ? TELE_PITCH : STRIDE); }
static unsigned work_bytes(void) { return strip_bytes() + SWEEP_BYTES; }

_Static_assert(sizeof(Ep7HandheldRenderScratch) <= SWEEP_BYTES, "tile scratch exceeds its pool allocation");

/* Same 16 KiB sequential cache eviction as the E-P7 High Res worker.
 * Sweep dedicated pool storage so eviction never touches a released frame.
 * Captured samples use read-only cached aliases. Native output stays uncached. */
void ep7hr_sweep(const volatile uint32_t *storage)
{
    for (unsigned i = 0; i < SWEEP_BYTES / sizeof(*storage); i++)
        (void)storage[i];
}

static void copy_aligned(uintptr_t dest, const uint8_t *strip, unsigned bytes)
{
    uint32_t *out = (uint32_t *)dest;
    const uint32_t *source = (const uint32_t *)strip;
    for (unsigned i = 0; i < bytes / sizeof(*out); i += 4) {
        out[i] = source[i];
        out[i + 1] = source[i + 1];
        out[i + 2] = source[i + 2];
        out[i + 3] = source[i + 3];
    }
}

/* The native JPEG/ORF workers still own full-pitch slots. Only the
 * central packed groups are committed. ORF compression removes the
 * alignment margin using the same crop descriptor as a regular 2x shot. */
static uintptr_t slot_offset(unsigned row)
{
    return tele ? (TELE_TOP + row) * STRIDE + TELE_BYTE_OFFSET : row * STRIDE;
}

static void store_strip(uintptr_t dest, const uint8_t *src, unsigned src_pitch)
{
    if (!tele) {
        copy_aligned(dest, src, STRIP_ROWS * STRIDE);
        return;
    }
    for (unsigned i = 0; i < STRIP_ROWS; i++)
        copy_aligned(dest + i * STRIDE, src + i * src_pitch, TELE_PITCH);
}

static int render_strip(const Ep7HandheldStack *stack, uint8_t *strip, unsigned first)
{
    void *work = strip + strip_bytes();
    if (tele)
        return ep7_handheld_tele_rows(stack, strip, first, work);
    return ep7_handheld_render_rows_scratch(&geometry, stack, strip, first, first + STRIP_ROWS, 22, work);
}

/* Overwrite the fourth exposure only after reading every source row for this
 * strip. Its two vertical taps are both at/above, or both at/below, the
 * destination row. Traversing toward the unread source protects the halo. */
unsigned ep7hr_merge_stripe(const Ep7HandheldStack *stack, uint8_t *strip,
                           unsigned done, unsigned end, int reverse, uintptr_t output)
{
    for (; done < end; done += STRIP_ROWS) {
        unsigned first = reverse ? row_count() - done - STRIP_ROWS : done;
        if (!record_group_still_owned())
            return REC_GROUP_INCOMPLETE;
        if (!render_strip(stack, strip, first))
            return REC_SAVE_FAILED;
        store_strip(output + slot_offset(first), strip, TELE_PITCH);
        ep7hr_delay(1);
    }
    return 0;
}

unsigned ep7hr_copy_composite(uintptr_t alias);

static unsigned reconstruct(const Ep7HandheldStack *stack, uint8_t *strip,
                            uintptr_t alias, uintptr_t unused_slot)
{
    const uintptr_t save_slot = RAW_BASE + (BURST_FRAMES - 1) * RAW_BYTES;
    /* Keep all cropped inputs immutable, even in the one-worker fallback. */
    stage_output = tele ? unused_slot : save_slot;
    int reverse = 0;
    for (unsigned i = 0; i < stack->count; i++) {
        if (stack->frames[i].roll_q14)
            stage_output = unused_slot;
        if (stack->frames[i].raw == (const uint8_t *)(save_slot - alias))
            reverse = stack->frames[i].y_q4 < 0;
    }
    unsigned rows = row_count();
    for (unsigned done = 0; done < rows; done += 128) {
        unsigned end = done + 128 < rows ? done + 128 : rows;
        unsigned failure = ep7hr_merge_stripe(stack, strip, done, end, reverse, stage_output);
        if (failure)
            return failure;
        ep7hr_progress(52 + 220 * end / rows);
    }
    return ep7hr_copy_composite(alias);
}

/* Use the unselected native frame for disjoint row ranges. If a selected
 * frame is the save slot, copy back only after all its readers return. */
static unsigned band_start(unsigned band)
{
    return band == WORKERS ? row_count() : band * (tele ? TELE_BAND : BAND_ROWS);
}
struct {
    volatile unsigned ticket, active, next_row, error;
} ep7hr_bands[WORKERS];
static unsigned merge_epoch;
static unsigned shown;
static Ep7HandheldStack shared_stack;
static uint8_t *private_strips;
static unsigned used_frames, selected_workers;

static void band_progress(void)
{
    unsigned rows = ep7hr_bands[0].next_row + ep7hr_bands[1].next_row + ep7hr_bands[2].next_row -
                    band_start(1) - band_start(2);
    unsigned fill = 52 + 220 * rows / row_count();
    if (fill >= shown + 6) {
        shown = fill;
        ep7hr_progress(fill);
    }
}

static unsigned render_band(unsigned band, unsigned ticket)
{
    uint8_t *strip = private_strips + band * work_bytes();
    const volatile uint32_t *evict = (const volatile uint32_t *)(strip + strip_bytes());
    ep7hr_sweep(evict);
    unsigned error = 0;
    for (unsigned y = ep7hr_bands[band].next_row; y < band_start(band + 1); y += STRIP_ROWS) {
        if (ticket && ep7hr_bands[band].ticket != ticket)
            break;
        if (!record_group_still_owned()) {
            error = REC_GROUP_INCOMPLETE;
            break;
        }
        if (!render_strip(&shared_stack, strip, y)) {
            error = REC_SAVE_FAILED;
            break;
        }
        store_strip(stage_output + slot_offset(y), strip, TELE_PITCH);
        ep7hr_bands[band].next_row = y + STRIP_ROWS;
        if (!ticket && !(y & 127u))
            band_progress();
        ep7hr_delay(1);
    }
    ep7hr_sweep(evict);
    return error;
}

void ep7hr_worker_run(unsigned argument)
{
    unsigned band = argument & 3u, ticket = argument & ~3u;
    if (!ticket || !band || band >= WORKERS || ep7hr_bands[band].ticket != ticket)
        return;
    ep7hr_bands[band].active = ticket;
    /* The REC_IMAGE task can revoke a request that hasn't started. Advertise
     * activity before checking again so it cannot release a live reader. */
    __asm__ volatile ("" ::: "memory");
    if (ep7hr_bands[band].ticket == ticket)
        ep7hr_bands[band].error = render_band(band, ticket);
    __asm__ volatile ("" ::: "memory");
    ep7hr_bands[band].active = 0;
}

unsigned ep7hr_copy_composite(uintptr_t alias)
{
    const uintptr_t output = RAW_BASE + (BURST_FRAMES - 1) * RAW_BYTES;
    if (stage_output == output)
        return record_group_still_owned() ? REC_NATIVE_HANDOFF : REC_GROUP_INCOMPLETE;
    ep7hr_progress(272);
    for (unsigned y = 0; y < row_count(); y += STRIP_ROWS) {
        if (!record_group_still_owned())
            return REC_GROUP_INCOMPLETE;
        uintptr_t off = slot_offset(y);
        store_strip(output + off, (const uint8_t *)(stage_output - alias + off), STRIDE);
        if (y && !(y & 511u))
            ep7hr_progress(272 + 44 * y / row_count());
        if (!(y & 15u))
            ep7hr_delay(1);
    }
    return record_group_still_owned() ? REC_NATIVE_HANDOFF : REC_GROUP_INCOMPLETE;
}

unsigned ep7hr_reconstruct_parallel(const Ep7HandheldStack *stack, uint8_t *strip, uintptr_t output)
{
    shared_stack.count = stack->count;
    for (unsigned i = 0; i < stack->count; i++) {
        shared_stack.frames[i].raw = stack->frames[i].raw;
        shared_stack.frames[i].x_q4 = stack->frames[i].x_q4;
        shared_stack.frames[i].y_q4 = stack->frames[i].y_q4;
        shared_stack.frames[i].roll_q14 = stack->frames[i].roll_q14;
    }
    private_strips = strip;
    stage_output = output;
    shown = 52;
    merge_epoch += 4;
    if (!merge_epoch)
        merge_epoch = 4;
    for (unsigned band = 0; band < WORKERS; band++) {
        ep7hr_bands[band].next_row = band_start(band);
        ep7hr_bands[band].error = 0;
    }
    __asm__ volatile ("" ::: "memory");
    for (unsigned band = 1; band < WORKERS; band++) {
        ep7hr_bands[band].ticket = merge_epoch;
        if (ep7hr_dispatch(band, merge_epoch | band))
            ep7hr_bands[band].ticket = 0;
    }

    unsigned error = render_band(0, 0);
    for (unsigned band = 1; band < WORKERS; band++) {
        /* Revoke a request that is still queued. If it starts between the
         * reads, the second check in the callback prevents any late writes. */
        if (error || ep7hr_bands[band].active != merge_epoch)
            ep7hr_bands[band].ticket = 0;
        while (ep7hr_bands[band].active == merge_epoch) {
            band_progress();
            ep7hr_delay(20);
        }
        ep7hr_bands[band].ticket = 0;
        if (ep7hr_bands[band].next_row > band_start(band))
            selected_workers++;
        if (!error)
            error = ep7hr_bands[band].error;
        if (!error && ep7hr_bands[band].next_row < band_start(band + 1))
            error = render_band(band, 0);
    }
    return error ? error : ep7hr_copy_composite(CACHE_ALIAS_DELTA);
}

static int register_frames(const uint8_t *const *inputs, Ep7HandheldStack *stack)
{
    static const uint8_t orders[2][4] = {{1, 2, 3, 0}, {2, 3, 0, 0}};
    registration_steps = 0;
    for (unsigned pass = 0; pass < 2; pass++) {
        const uint8_t *ordered[BURST_FRAMES];
        unsigned count = BURST_FRAMES - pass;
        for (unsigned i = 0; i < count; i++)
            ordered[i] = inputs[orders[pass][i]];
        unsigned retained = ep7_handheld_prepare(tele ? &ep7_tele_geometry : &geometry, ordered, count, &scratch, stack, candidate_done);
        unsigned tried = 0, matched = 0, phases = 0, local = 0;
        for (unsigned i = 1; i < count; i++) {
            unsigned to = orders[pass][i];
            tried |= ((scratch.tried >> i) & 1u) << to;
            matched |= ((scratch.matched >> i) & 1u) << to;
            phases |= ((scratch.phase_diverse >> i) & 1u) << to;
            local |= ((scratch.local_fit >> i) & 1u) << to;
        }
        ep7hr_profile_alignment(pass, tried, matched, phases, local);
        if (retained == EP7_HANDHELD_MAX_FRAMES)
            return 1;
        if (!record_group_still_owned())
            break;
    }
    return 0;
}

static unsigned frame_mask(const uint8_t *const *inputs, const Ep7HandheldStack *stack)
{
    unsigned used = 0;
    for (unsigned j = 0; j < stack->count; j++)
        for (unsigned i = 0; i < BURST_FRAMES; i++)
            if (inputs[i] == stack->frames[j].raw)
                used |= 1u << i;
    return used;
}

static unsigned merge_burst(uint8_t kind)
{
    if (kind >= RECORD_KINDS)
        return REC_BAD_RECORD_KIND;
    if (!wait_for_raw_jobs())
        return REC_RAW_TIMEOUT;
    if (!record_group_still_owned())
        return REC_GROUP_INCOMPLETE;
    ep7hr_profile_mark(HR_RAW_READY);
    volatile uint32_t *cancel = (volatile uint32_t *)(CANCEL_TABLE + kind * 216u);
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        if (cancel[frame_ids[i] * 2])
            return REC_GROUP_INCOMPLETE;
    /* All corrected inputs are queued behind this job. Retire every source
     * through the native cancellation path, releasing only a finished result. */
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        cancel[frame_ids[i] * 2] = 1;
    ep7hr_progress(32);
    unsigned bytes = REG32(0x8050u) == 0 ? WORKERS * work_bytes() : work_bytes();
    uint8_t *strip = ep7hr_pool_get(bytes);
    if (!strip && bytes != work_bytes()) {
        bytes = work_bytes();
        strip = ep7hr_pool_get(bytes);
    }
    if (!strip)
        return REC_NO_HEADER_MEMORY;
    uintptr_t alias = 0;
    if ((uintptr_t)strip >= 0xa0000000u && (uintptr_t)strip <= 0xc0000000u - bytes) {
        alias = CACHE_ALIAS_DELTA;
        ep7hr_sweep((const volatile uint32_t *)((uintptr_t)strip + strip_bytes() - alias));
    }
    const uint8_t *inputs[BURST_FRAMES];
    for (unsigned i = 0; i < BURST_FRAMES; i++)
        inputs[i] = (const uint8_t *)(RAW_BASE + i * RAW_BYTES - alias);
    Ep7HandheldStack stack;
    unsigned status = REC_NO_MATCH;
    ep7hr_profile_mark(HR_ALIGN_BEGIN);
    int matched = register_frames(inputs, &stack);
    ep7hr_profile_mark(HR_ALIGN_END);
    if (!matched) {
        status = record_group_still_owned() ? REC_NO_MATCH : REC_GROUP_INCOMPLETE;
        goto done;
    }
    status = REC_GROUP_INCOMPLETE;
    if (record_group_still_owned()) {
        used_frames = frame_mask(inputs, &stack);
        ep7hr_progress(52);
        uint8_t *work = (uint8_t *)((uintptr_t)strip - alias);
        ep7hr_profile_mark(HR_RENDER_BEGIN);
        selected_workers = 1;
        for (unsigned i = 0; i < BURST_FRAMES; i++) {
            if (!(used_frames & (1u << i))) {
                uintptr_t stage = RAW_BASE + i * RAW_BYTES;
                status = alias && bytes > work_bytes() ? ep7hr_reconstruct_parallel(&stack, work, stage) :
                                                       reconstruct(&stack, work, alias, stage);
                break;
            }
        }
        ep7hr_profile_mark(HR_RENDER_END);
        if (status == REC_NATIVE_HANDOFF) {
            cancel[frame_ids[BURST_FRAMES - 1] * 2] = 0;
            ep7hr_progress(320);
        }
    }
done:
    if (alias)
        ep7hr_sweep((const volatile uint32_t *)((uintptr_t)strip + strip_bytes() - alias));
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

uintptr_t ep7hr_jpeg_size(uintptr_t job, uint16_t *saved)
{
    uintptr_t cap = REG32(job + JOB_EXIF);
    unsigned aspect = *(const uint8_t *)(job + 283);
    if (!cap || REG16(job + JOB_MODE) != MODE_NORMAL ||
        *(const uint8_t *)(job + 298) != 1 || aspect < 1 || aspect > 9)
        return 0;
    if (REG16(cap + 24042) != 200)
        return 0;
    *saved = REG16(cap + 24028);
    REG16(cap + 24028) = EP7HR_TELE_SIZE;
    return cap + 24028;
}

void ep7hr_job_setup(uintptr_t context, uintptr_t capture)
{
    if (!context || !capture)
        return;
    if (record_claimed && record_result == REC_NATIVE_HANDOFF)
        ep7hr_profile_image_begin(context, capture);
    if (REG16(context + JOB_MODE) != MODE_NORMAL)
        return;

    unsigned handle = REG32(context + JOB_FIRST_HANDLE);
    if ((!ep7hr_capture_owner && !frames_started) ||
        REG32(context + JOB_EXIF) != capture || REG16(context + JOB_MULTI_COUNT) ||
        handle == 0 || handle >= FRAME_TABLE_ENTRIES)
        return;

    unsigned group = frame_group(handle);
    if (group < FIRST_GROUP_FRAME || group >= FIRST_GROUP_FRAME + BURST_FRAMES)
        return;
    unsigned kind = *(const uint8_t *)(context + JOB_KIND);
    if (kind >= RECORD_KINDS)
        return;
    if (record_claimed) {
        /* Retire individually identified exposures even if admission failed
         * before all four buffers could be latched together. */
        if (record_result != REC_NATIVE_HANDOFF)
            REG32(CANCEL_TABLE + kind * 216u + handle * 8u) = 1;
        /* The composite occupies the original center. Preserve the native
         * 200% marker for both the JPEG scaler and the physical ORF crop. */
        return;
    }
    if (group != FIRST_GROUP_FRAME)
        return;
    record_claimed = 1;
    tele = REG16(capture + 24042) == 200;
    ep7hr_writing = 1;
    ep7hr_profile_mark(HR_RECORD_ENTER);
    ep7hr_progress(12);
    used_frames = selected_workers = 0;
    unsigned final_handle = 0;
    record_result = REC_GROUP_INCOMPLETE;
    if (wait_for_frame_group(handle)) {
        ep7hr_profile_mark(HR_GROUP_READY);
        ep7hr_progress(16);
        final_handle = frame_ids[BURST_FRAMES - 1];
        ep7rec_status = REC_MERGE;
        record_result = merge_burst(kind);
    }
    if (record_result != REC_NATIVE_HANDOFF)
        REG32(CANCEL_TABLE + kind * 216u + handle * 8u) = 1;
    ep7rec_status = record_result;
    ep7hr_profile_result(record_result, kind, final_handle, used_frames, selected_workers);
    ep7hr_progress_clear();
    ep7hr_writing = 0;
}
