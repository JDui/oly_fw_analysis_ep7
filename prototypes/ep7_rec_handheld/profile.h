#ifndef EP7_REC_HANDHELD_PROFILE_H
#define EP7_REC_HANDHELD_PROFILE_H

#include <stdint.h>

enum {
    HR_ARMED,
    HR_RAW_READY,
    HR_ALIGN_BEGIN,
    HR_ALIGN_END,
    HR_RENDER_BEGIN,
    HR_RENDER_END,
    HR_IMAGE_BEGIN,
    HR_IMAGE_END,
    HR_FILE_BEGIN,
    HR_FILE_END,
    HR_SHOOT_IDLE,
    HR_RECORD_DONE,
    HR_TAKE_1,
    HR_TAKE_2,
    HR_TAKE_3,
    HR_TAKE_4,
    HR_RECORD_ENTER,
    HR_GROUP_READY,
    HR_HALF_BEFORE_RAW,
    HR_STAMP_COUNT,
};

void ep7hr_profile_arm(uint32_t owner);
void ep7hr_profile_mark(unsigned point);
void ep7hr_profile_alignment(unsigned pass, unsigned tried, unsigned matched, unsigned phases, unsigned local);
void ep7hr_profile_result(unsigned code, unsigned kind, unsigned final_handle, unsigned used, unsigned workers);
void ep7hr_profile_image_begin(uintptr_t job, uintptr_t capture);
void ep7hr_profile_image_end(uintptr_t job);
void ep7hr_profile_file_begin(uintptr_t job);
void ep7hr_profile_file_end(uintptr_t job);
void ep7hr_profile_record_done(uint32_t owner);
void ep7hr_profile_export(void);

#endif
