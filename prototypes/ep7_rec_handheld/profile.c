#include "profile.h"

#define WORD(address) (*(volatile const uint32_t *)(address))
#define HALF(address) (*(volatile const uint16_t *)(address))
#define BYTE(address) (*(volatile const uint8_t *)(address))

enum {
    JOB_CAPTURE = 28,
    JOB_HANDLE = 56,
    JOB_STATUS = 192,
    JOB_KIND = 280,
    CAPTURE_FORMAT = 23920,
    NATIVE_HANDOFF = 27,
};

typedef struct {
    uint32_t owner, start, seen;
    uint32_t stamps[HR_STAMP_COUNT];
    uint32_t alignment[2];
    uintptr_t image_job, capture, file_job;
    unsigned result, kind, handle, used, workers, format, file_status;
} Profile;

volatile uint32_t ep7hr_clock_ticks;
volatile uint32_t ep7hr_press_tick;
extern volatile uint32_t ep7hr_capture_owner, ep7hr_writing;
static Profile profile;
static unsigned export_pending;

void *ep7hr_open(const char *path, const char *mode);
unsigned ep7hr_write(void *file, const char *data, unsigned bytes);
int ep7hr_close(void *file);

static int seen(unsigned point)
{
    return (profile.seen >> point) & 1u;
}

void ep7hr_profile_mark(unsigned point)
{
    if (profile.owner && !seen(point)) {
        profile.stamps[point] = ep7hr_clock_ticks - profile.start;
        profile.seen |= 1u << point;
        export_pending = 1;
    }
}

void ep7hr_profile_arm(uint32_t owner)
{
    /* Pending callbacks need the capture and handle set anew on each Rec. */
    profile.start = ep7hr_press_tick;
    profile.owner = owner;
    profile.seen = 0;
    profile.alignment[0] = profile.alignment[1] = 0;
    profile.result = profile.handle = 0;
    profile.image_job = profile.capture = profile.file_job = 0;
    profile.file_status = UINT32_MAX;
    profile.format = UINT32_MAX;
    ep7hr_profile_mark(HR_ARMED);
}

void ep7hr_profile_alignment(unsigned pass, unsigned tried, unsigned matched, unsigned phases, unsigned local)
{
    if (profile.owner && pass < 2)
        profile.alignment[pass] = tried | (matched << 4) | (phases << 8) | (local << 12);
}

void ep7hr_profile_result(unsigned code, unsigned kind, unsigned final_handle, unsigned used, unsigned workers)
{
    if (!profile.owner)
        return;
    profile.kind = kind;
    profile.handle = final_handle;
    profile.used = used;
    profile.workers = workers;
    profile.result = code;
    export_pending = 1;
}

static int matches(uintptr_t job, uintptr_t capture)
{
    return capture && profile.handle && WORD(job + JOB_CAPTURE) == capture &&
           WORD(job + JOB_HANDLE) == profile.handle && BYTE(job + JOB_KIND) == profile.kind;
}

void ep7hr_profile_image_begin(uintptr_t job, uintptr_t capture)
{
    if (profile.result == NATIVE_HANDOFF && !seen(HR_IMAGE_BEGIN) && matches(job, capture)) {
        profile.image_job = job;
        profile.capture = capture;
        profile.format = HALF(capture + CAPTURE_FORMAT);
        ep7hr_profile_mark(HR_IMAGE_BEGIN);
    }
}

void ep7hr_profile_image_end(uintptr_t job)
{
    if (job == profile.image_job && matches(job, profile.capture))
        ep7hr_profile_mark(HR_IMAGE_END);
}

void ep7hr_profile_file_begin(uintptr_t job)
{
    if (seen(HR_IMAGE_END) && !seen(HR_FILE_BEGIN) && matches(job, profile.capture)) {
        profile.file_job = job;
        ep7hr_profile_mark(HR_FILE_BEGIN);
    }
}

void ep7hr_profile_file_end(uintptr_t job)
{
    if (job == profile.file_job && seen(HR_FILE_BEGIN) && !seen(HR_FILE_END)) {
        profile.file_status = HALF(job + JOB_STATUS);
        ep7hr_profile_mark(HR_FILE_END);
    }
}

void ep7hr_profile_record_done(uint32_t owner)
{
    if (profile.result && profile.owner == owner &&
        (profile.result != NATIVE_HANDOFF || seen(HR_FILE_END)))
        ep7hr_profile_mark(HR_RECORD_DONE);
}

static uint32_t stamp(unsigned point)
{
    return seen(point) ? profile.stamps[point] : UINT32_MAX;
}

static uint32_t interval(unsigned first, unsigned last)
{
    return seen(first) && seen(last) ? profile.stamps[last] - profile.stamps[first] : UINT32_MAX;
}

static char *field(char *dest, uint32_t value, char separator)
{
    if (value != UINT32_MAX) {
        char digits[10];
        unsigned n = 0;
        do {
            digits[n++] = (char)('0' + value % 10u);
            value /= 10u;
        } while (value);
        while (n)
            *dest++ = digits[--n];
    }
    *dest++ = separator;
    return dest;
}

/* The stock HLS_EVENT task already uses this file service for card work.
 * Export only after the Rec-owned worker has yielded the shooting controls.
 * Reading a log never depends on a photo having been saved. */
void ep7hr_profile_export(void)
{
    /* This hook observes the physical half press. Never use it to advance
     * the capture or write the card while the RAW queue is still pending. */
    if (profile.owner && !profile.result && seen(HR_TAKE_4) && !seen(HR_RAW_READY))
        ep7hr_profile_mark(HR_HALF_BEFORE_RAW);
    if (!export_pending || !profile.result || ep7hr_capture_owner || ep7hr_writing)
        return;
    if (profile.result == NATIVE_HANDOFF && seen(HR_IMAGE_BEGIN) && !seen(HR_FILE_END))
        return;
    static const char header[] =
        "body_status_code,native_file_status,format,used_frame_mask,worker_cpus,"
        "rec_to_arm_ticks,rec_to_raw_ticks,registration_ticks,reconstruction_ticks,"
        "rec_image_ticks,file_queue_ticks,rec_file_ticks,rec_to_file_done_ticks,"
        "rec_to_shoot_idle_ticks,rec_to_record_done_ticks,rec_to_ready_boundary_ticks,"
        "tried_2,matched_2,phase_2,tried_3,matched_3,phase_3,"
        "rec_to_take1_ticks,rec_to_take2_ticks,rec_to_take3_ticks,rec_to_take4_ticks,"
        "rec_to_first_record_job_ticks,local_2,local_3,"
        "rec_to_group_ready_ticks,group_to_raw_ticks,rec_to_early_half_press_ticks\r\n";
    char buffer[sizeof(header) + 32 * 11 + 1];
    char *dest = buffer;
    for (unsigned i = 0; i < sizeof(header) - 1; i++)
        *dest++ = header[i];
    uint32_t idle = stamp(HR_SHOOT_IDLE), done = stamp(HR_RECORD_DONE);
    const uint32_t values[] = {
        profile.result, profile.file_status, profile.format, profile.used, profile.workers,
        stamp(HR_ARMED), stamp(HR_RAW_READY), interval(HR_ALIGN_BEGIN, HR_ALIGN_END),
        interval(HR_RENDER_BEGIN, HR_RENDER_END), interval(HR_IMAGE_BEGIN, HR_IMAGE_END),
        interval(HR_IMAGE_END, HR_FILE_BEGIN), interval(HR_FILE_BEGIN, HR_FILE_END),
        stamp(HR_FILE_END), idle, done, idle > done ? idle : done,
        profile.alignment[0] & 15u, (profile.alignment[0] >> 4) & 15u, (profile.alignment[0] >> 8) & 15u,
        profile.alignment[1] & 15u, (profile.alignment[1] >> 4) & 15u, (profile.alignment[1] >> 8) & 15u,
        stamp(HR_TAKE_1), stamp(HR_TAKE_2), stamp(HR_TAKE_3), stamp(HR_TAKE_4),
        stamp(HR_RECORD_ENTER),
        profile.alignment[0] >> 12, profile.alignment[1] >> 12,
        stamp(HR_GROUP_READY), interval(HR_GROUP_READY, HR_RAW_READY), stamp(HR_HALF_BEFORE_RAW),
    };
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        dest = field(dest, values[i], i + 1 == sizeof(values) / sizeof(values[0]) ? '\r' : ',');
    *dest++ = '\n';
    unsigned saved = profile.seen;
    void *file = ep7hr_open("C:\\EP7TIME.CSV", "w");
    if (file) {
        unsigned wrote = ep7hr_write(file, buffer, (unsigned)(dest - buffer));
        if (!ep7hr_close(file) && wrote == 1 && profile.seen == saved)
            export_pending = 0;
    }
}
