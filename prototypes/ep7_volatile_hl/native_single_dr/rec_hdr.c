#include <stdint.h>

#ifdef EP7_REC_HANDHELD
int ep7hr_arm(uint32_t owner);
void ep7hr_disarm(uint32_t owner);
uint32_t ep7hr_flash_is_up(void);
#endif

enum {
    BRACKET_FRAMES = 5,
    REC_VIEW_TIME = 19,
    SCENE_PROGRAM = 24,
    FIRST_CURTAIN = 166,
    HDR_COMPOSITE = 600,
    ELECTRONIC_SHUTTER = 764,
    CONTINUOUS = 1487,
    CONTINUOUS_SPEED = 1493,
    BRACKET_KIND = 1494,
    CONTINUOUS_RECIPE = 1555,
    DRIVE = 3281,
    SINGLE_MECHANICAL = 0,
    SINGLE_ANTI_SHOCK = 12,
    SINGLE_SILENT = 30,
    ATT_CONSECUTIVE = 1,
    ATT_CONTINUOUS = 8,
    ATT_HDR = 512,
    ATT_PIXSHIFT = 16384,
    ATT_SILENT_BURST = 65536,
    HDR1 = 1,
    HDR_BRACKET = 4,
    HDR1_FRAMES = 4,
    SHOOTING_CURRENT = 788,
    SHOOTING_NEXT = 792,
    STANDBY = 17,
    READY_TRIG2 = 20,
    READY_FINISH = 21,
    READY = 22,
    CAPTURE_STANDBY = 1,
    CAPTURE_READY_FINISH = 4,
    HALF_PRESS_KEY = 0x02000100,
    FULL_PRESS_KEY = 0x02000101,
    RELEASE_DOWN_HISTORY = 5,
    FULL_PRESS_EVENT = 4,
    SET_FULL_RELEASE = 0x40000100,
    CLEAR_FULL_RELEASE = 0x20000100,
};

uint32_t ep7rec_get(unsigned property);
uint32_t ep7rec_get_setting(unsigned property);
void ep7rec_write_effective(unsigned property, unsigned value);
uint32_t ep7rec_settings_inhibit(void);
uint32_t ep7rec_get_trigger(void);
uint32_t ep7rec_judge_sequence(uint32_t owner);
void ep7rec_publish_sequence(uint32_t sequence);
void ep7rec_latch_release(unsigned bits);
void ep7rec_full_release(uint32_t owner, unsigned operation);
void ep7rec_sync_release_keys(uint32_t owner);
void ep7rec_set_release_event(unsigned event);
uint32_t ep7rec_read_key(unsigned key);
void ep7rec_release_from_ready(uint32_t owner);

/* Only the shooting task owns the temporary HDR settings. */
static uint32_t ep7rec_owner;
/* The exposure task reads this from the uncached overlay state. */
volatile uint32_t ep7rec_release_queued;

/* Last Rec milestone for the BODY version display. No capture decisions use it. */
enum {
    REC_CONTEXT = 4,
    REC_MODE,
    REC_PROPERTIES,
    REC_TRIGGER,
    REC_CLEANED,
    REC_CAPTURE_STATE,
    REC_RELEASE_LOCKED,
    REC_BUSY,
    REC_RELEASE_QUEUED,
    REC_BURST_FINISHED,
    REC_FOCUS_SKIPPED,
};

volatile uint32_t ep7rec_status;
const uint16_t ep7rec_version_labels[][8] = {
    u"1.1v" EP7HL_REC_RELEASE_SUFFIX,
    u"1.1K" EP7HL_REC_RELEASE_SUFFIX, /* Recognized press. */
    u"1.1Q" EP7HL_REC_RELEASE_SUFFIX, /* Event prepared for posting. */
    u"1.1D" EP7HL_REC_RELEASE_SUFFIX, /* Marked event dispatched. */
    [REC_CONTEXT] = u"1.1C" EP7HL_REC_RELEASE_SUFFIX,
    [REC_MODE] = u"1.1M" EP7HL_REC_RELEASE_SUFFIX,
    [REC_PROPERTIES] = u"1.1P" EP7HL_REC_RELEASE_SUFFIX,
    [REC_TRIGGER] = u"1.1T" EP7HL_REC_RELEASE_SUFFIX,
    [REC_CLEANED] = u"1.1F" EP7HL_REC_RELEASE_SUFFIX,
    [REC_CAPTURE_STATE] = u"1.1S" EP7HL_REC_RELEASE_SUFFIX,
    [REC_RELEASE_LOCKED] = u"1.1L" EP7HL_REC_RELEASE_SUFFIX,
    [REC_BUSY] = u"1.1W" EP7HL_REC_RELEASE_SUFFIX,
    [REC_RELEASE_QUEUED] = u"1.1R" EP7HL_REC_RELEASE_SUFFIX,
    [REC_BURST_FINISHED] = u"1.1U" EP7HL_REC_RELEASE_SUFFIX,
    [REC_FOCUS_SKIPPED] = u"1.1N" EP7HL_REC_RELEASE_SUFFIX,
#ifdef EP7_REC_HANDHELD
    u"1.1B" EP7HL_REC_RELEASE_SUFFIX, /* Merging */
    u"1.1J" EP7HL_REC_RELEASE_SUFFIX, /* Merged ORF saved */
    u"1.1A" EP7HL_REC_RELEASE_SUFFIX, /* Insufficient aligned or phase-diverse inputs */
    u"1.1X" EP7HL_REC_RELEASE_SUFFIX, /* RAW or file service refused */
    u"1.1V" EP7HL_REC_RELEASE_SUFFIX, /* Last take dispatched */
    u"1.1E" EP7HL_REC_RELEASE_SUFFIX, /* Incomplete frame group */
    u"1.1G" EP7HL_REC_RELEASE_SUFFIX, /* Reference job grouped */
    u"1.1H" EP7HL_REC_RELEASE_SUFFIX, /* Reference ORF header unavailable or invalid */
    u"1.1I" EP7HL_REC_RELEASE_SUFFIX, /* RAW recording queue timed out */
    u"1.1Y" EP7HL_REC_RELEASE_SUFFIX, /* Reference path or close unavailable, or name collision */
    u"1.1Z" EP7HL_REC_RELEASE_SUFFIX, /* Recording kind is outside the native cancel table */
    u"1.1O" EP7HL_REC_RELEASE_SUFFIX, /* No temporary record memory */
    u"1.1g" EP7HL_REC_RELEASE_SUFFIX, /* Reconstructed RAW handed to its native save job */
#endif
};

static int effective_settings_available(void)
{
    /* The typed setter queues writes on other cores. This scope needs the
     * synchronous path for both admission and terminal restoration. */
    return (*(volatile const uint32_t *)0xa272e420u & 4u) &&
           *(volatile const uint32_t *)0x8050u == 0;
}

static int still_release_enabled(uint32_t owner)
{
    /* The stock AUTO_RELEASE_ENABLE command sets _activeRelease. Its
     * _isTakePicture field requests an immediate shot and is normally zero.
     * Mask 0x2 belongs to the interval session. */
    return *(volatile const uint32_t *)0x61facce0u &&
           !(*(volatile const uint32_t *)(owner + 728u) & 2u);
}

static uint32_t selector(uint32_t owner, unsigned offset)
{
    return *(const uint32_t *)(owner + offset);
}

static int selected_single_drive(uint32_t drive)
{
    uint32_t electronic = ep7rec_get(ELECTRONIC_SHUTTER);
    uint32_t first_curtain = ep7rec_get(FIRST_CURTAIN);
    return (drive == SINGLE_MECHANICAL && electronic == 0 && first_curtain == 0) ||
           (drive == SINGLE_ANTI_SHOCK && electronic == 0 && first_curtain == 1) ||
           (drive == SINGLE_SILENT && electronic == 1 && first_curtain == 0);
}

#ifdef EP7_REC_HANDHELD
/* The stock Silent H shutter/drive values for this request only. */
static const struct {
    uint16_t id, value;
} handheld_settings[] = {
    /* 6088a713 snapshots SID 19 into the native review timer. Suppress
     * review before that snapshot, not just at the later display check.
     * The same owner restores the effective value on exit and rollback. */
    {REC_VIEW_TIME, 0},
    {FIRST_CURTAIN, 0},
    {ELECTRONIC_SHUTTER, 1},
    {CONTINUOUS_SPEED, 2},
    {CONTINUOUS_RECIPE, 1},
    {CONTINUOUS, 1},
};

enum { HANDHELD_SETTINGS = sizeof(handheld_settings) / sizeof(handheld_settings[0]) };
static uint32_t previous_settings[HANDHELD_SETTINGS];
static unsigned overridden_settings;

static int prepare_handheld_settings(void)
{
    for (unsigned i = 0; i < HANDHELD_SETTINGS; i++)
        previous_settings[i] = ep7rec_get(handheld_settings[i].id);

    for (unsigned i = 0; i < HANDHELD_SETTINGS; i++) {
        unsigned id = handheld_settings[i].id;
        unsigned value = handheld_settings[i].value;
        if (previous_settings[i] == value)
            continue;
        overridden_settings |= 1u << i;
        ep7rec_write_effective(id, value);
        if (ep7rec_get(id) != value)
            return 0;
    }
    return 1;
}
#endif

static int restore_capture_settings(void)
{
    /* Only undo the effective values owned by this request. */
#ifdef EP7_REC_HANDHELD
    for (unsigned i = HANDHELD_SETTINGS; i;) {
        --i;
        if (!(overridden_settings & (1u << i)))
            continue;
        unsigned id = handheld_settings[i].id;
        unsigned value = handheld_settings[i].value;
        if (ep7rec_get(id) == value) {
            ep7rec_write_effective(id, previous_settings[i]);
            if (ep7rec_get(id) == value)
                continue;
        }
        overridden_settings &= ~(1u << i);
    }
    return overridden_settings == 0;
#else
    if (ep7rec_get(CONTINUOUS) == 1)
        ep7rec_write_effective(CONTINUOUS, 0);
    if (ep7rec_get(HDR_COMPOSITE) == HDR1)
        ep7rec_write_effective(HDR_COMPOSITE, 0);
    if (ep7rec_get(BRACKET_KIND) == HDR_BRACKET)
        ep7rec_write_effective(BRACKET_KIND, 0);
    if (ep7rec_get(BRACKET_FRAMES) == HDR1_FRAMES)
        ep7rec_write_effective(BRACKET_FRAMES, 0);
    return ep7rec_get(CONTINUOUS) != 1 &&
           ep7rec_get(HDR_COMPOSITE) != HDR1 &&
           ep7rec_get(BRACKET_KIND) != HDR_BRACKET &&
           ep7rec_get(BRACKET_FRAMES) != HDR1_FRAMES;
#endif
}

static void queue_full_release(uint32_t owner)
{
    ep7rec_release_queued = 1;
    ep7rec_status = REC_RELEASE_QUEUED;
    ep7rec_set_release_event(FULL_PRESS_EVENT);
    ep7rec_latch_release(RELEASE_DOWN_HISTORY);
    ep7rec_full_release(owner, SET_FULL_RELEASE);
}

static void release_rec_keys(uint32_t owner)
{
    ep7rec_full_release(owner, CLEAR_FULL_RELEASE);
    ep7rec_sync_release_keys(owner);
    ep7rec_release_queued = 0;
}

void ep7rec_end(uint32_t owner)
{
    if (!ep7rec_owner || ep7rec_owner != owner)
        return;
    if (ep7rec_release_queued)
        release_rec_keys(owner);
    if (!effective_settings_available() || !restore_capture_settings())
        return;

#ifdef EP7_REC_HANDHELD
    ep7hr_disarm(owner);
#endif
    ep7rec_owner = 0;
    ep7rec_publish_sequence(ep7rec_judge_sequence(owner));
#ifdef EP7_REC_HANDHELD
    if (ep7rec_status >= 15)
        return;
#endif
    ep7rec_status = REC_CLEANED;
}

/* Return 1 to continue through stock standby admission. A completed half
 * press instead uses the stock READY_FINISH full-press transition here. */
int ep7rec_begin(uint32_t owner, unsigned capture_state)
{
    if (capture_state != CAPTURE_STANDBY && capture_state != CAPTURE_READY_FINISH) {
        ep7rec_status = REC_CAPTURE_STATE;
        return 0;
    }
    unsigned expected = capture_state == CAPTURE_STANDBY ? STANDBY : READY_FINISH;
    if (!owner || ep7rec_owner || ep7rec_settings_inhibit() || ep7rec_get_trigger() ||
        selector(owner, SHOOTING_CURRENT) != expected || selector(owner, SHOOTING_NEXT) != expected) {
        ep7rec_status = REC_BUSY;
        return 0;
    }
    if (!still_release_enabled(owner)) {
        ep7rec_status = REC_RELEASE_LOCKED;
        return 0;
    }
    if (!effective_settings_available()) {
        ep7rec_status = REC_CONTEXT;
        return 0;
    }
    if (expected == READY_FINISH &&
        (ep7rec_read_key(HALF_PRESS_KEY) != 0 || ep7rec_read_key(FULL_PRESS_KEY) == 0)) {
        ep7rec_status = REC_CAPTURE_STATE;
        return 0;
    }

    uint32_t scene = ep7rec_get(SCENE_PROGRAM);
    uint32_t drive = ep7rec_get_setting(DRIVE);
    if (scene < 3 || scene > 6 || ep7rec_get(CONTINUOUS) != 0 ||
        ep7rec_get(HDR_COMPOSITE) != 0 || ep7rec_get(BRACKET_KIND) != 0 ||
        ep7rec_get(BRACKET_FRAMES) != 0 || !selected_single_drive(drive)) {
        ep7rec_status = REC_MODE;
        return 0;
    }

#ifdef EP7_REC_HANDHELD
    if (ep7hr_flash_is_up() != 0 ||
        ep7rec_get(CONTINUOUS_SPEED) != 0 || ep7rec_get(CONTINUOUS_RECIPE) != 0) {
        ep7rec_status = REC_MODE;
        return 0;
    }
    if (!ep7hr_arm(owner)) {
        ep7rec_status = REC_BUSY;
        return 0;
    }
    ep7rec_owner = owner;
    if (prepare_handheld_settings()) {
        uint32_t sequence = ep7rec_judge_sequence(owner);
        if ((sequence & (ATT_HDR | ATT_PIXSHIFT | ATT_CONSECUTIVE)) == (ATT_PIXSHIFT | ATT_CONSECUTIVE)) {
#else
    ep7rec_owner = owner;
    /* Stock single-drive rows clear 1487. JudgeSeqAtt only reads the HDR
     * recipe when 1487 is set, so enable it just for this Rec sequence. */
    ep7rec_write_effective(BRACKET_FRAMES, HDR1_FRAMES);
    ep7rec_write_effective(BRACKET_KIND, HDR_BRACKET);
    ep7rec_write_effective(HDR_COMPOSITE, HDR1);
    ep7rec_write_effective(CONTINUOUS, 1);
    if (ep7rec_get(CONTINUOUS) == 1 && ep7rec_get(HDR_COMPOSITE) == HDR1 &&
        ep7rec_get(BRACKET_KIND) == HDR_BRACKET && ep7rec_get(BRACKET_FRAMES) == HDR1_FRAMES) {
        uint32_t sequence = ep7rec_judge_sequence(owner);
        /* Silent H/L is an automatic burst route. The shutter controller
         * reads property 764 separately, so HDR must use the native HDR route
         * with that property intact, including for the electronic shutter. */
        uint32_t mask = ATT_HDR | ATT_CONTINUOUS | ATT_SILENT_BURST;
        if ((sequence & mask) == (ATT_HDR | ATT_CONTINUOUS)) {
#endif
            ep7rec_publish_sequence(sequence);
            ep7rec_status = REC_TRIGGER;
            if (expected == READY_FINISH) {
                queue_full_release(owner);
                ep7rec_release_from_ready(owner);
                if (selector(owner, SHOOTING_NEXT) != READY_TRIG2)
                    ep7rec_end(owner);
                return 0;
            }
            return 1;
        }
    }

    ep7rec_status = REC_PROPERTIES;
    if (restore_capture_settings()) {
#ifdef EP7_REC_HANDHELD
        ep7hr_disarm(owner);
#endif
        ep7rec_owner = 0;
    }
    return 0;
}

void ep7rec_after_standby_guard(uint32_t owner)
{
    if (ep7rec_owner != owner)
        return;
    if (selector(owner, SHOOTING_NEXT) != READY) {
        ep7rec_end(owner);
        return;
    }
    /* Keep the full release pending through metering and the HDR burst. */
    queue_full_release(owner);
}

void ep7rec_at_burst_limit(uint32_t owner)
{
    if (ep7rec_owner != owner || !ep7rec_release_queued)
        return;
    /* The next end-of-capture step rebuilds history from the event kind.
     * Resample the physical keys so it cannot rearm Rec's synthetic press. */
    release_rec_keys(owner);
#ifdef EP7_REC_HANDHELD
    if (ep7rec_status >= 15)
        return;
#endif
    ep7rec_status = REC_BURST_FINISHED;
}

void ep7rec_on_trigger_reset(uint32_t owner)
{
    /* The normal exit from STANDBY clears the native trigger mask before
     * entering READY. This reset is part of starting the Rec sequence. */
    if (ep7rec_owner == owner && ep7rec_release_queued &&
        selector(owner, SHOOTING_CURRENT) == STANDBY && selector(owner, SHOOTING_NEXT) == READY)
        return;
    ep7rec_end(owner);
}
