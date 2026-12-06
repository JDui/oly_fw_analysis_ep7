/* SPDX-License-Identifier: Apache-2.0
 * E-P7 1.1 High Res capture/record seams adapted from Caduceus high_res
 * (Copyright 2026 cakelesscoder), see NOTICE.
 */
.text

/* Mid-function hooks must also preserve live caller registers and MDR. */
.macro save_volatile
    add -32,sp
    mov d0,(12,sp)
    mov d1,(16,sp)
    mov a0,(20,sp)
    mov a1,(24,sp)
    mov mdr,d1
    mov d1,(28,sp)
.endm

.macro restore_volatile
    mov (28,sp),d1
    mov d1,mdr
    mov (12,sp),d0
    mov (16,sp),d1
    mov (20,sp),a0
    mov (24,sp),a1
    add 32,sp
.endm

.global ep7dr_hr_judge_bridge
ep7dr_hr_judge_bridge:
    mov (_ep7hr_capture_owner),a1
    cmp 0,a1
    beq 1f
    mov 1,d0
    ret [],4
1:
    jmp ep7rec_native_get

.global ep7dr_hr_lookup_bridge
ep7dr_hr_lookup_bridge:
    cmp 0xf0c1,d0
    bne 1f
    mov (_ep7hr_capture_owner),a1
    cmp 0,a1
    beq 1f
    mov ep7hr_pixel_shift_param,a0
    ret [d2],20
1:
    cmp 0,d1
    beq 2f
    mov d2,d1
    exthu d1
    jmp ep7hr_lookup_resume
2:
    jmp ep7hr_lookup_registry

/* TEXP caches the stock F0C1 value pointer at startup. During a Rec burst,
 * pass a null pointer so the native getter uses the scoped registry entry. */
.global ep7dr_hr_cached_pixel_shift_bridge
ep7dr_hr_cached_pixel_shift_bridge:
    mov (_ep7hr_capture_owner),a0
    cmp 0,a0
    bne 1f
    mov (0x622a0b74),a0
    jmp ep7hr_parameter
1:
    mov 0,a0
    jmp ep7hr_parameter

.global ep7dr_hr_alloc_bridge
ep7dr_hr_alloc_bridge:
    cmp 1,d0
    beq 1f
    jmp ep7hr_alloc_resume
1:
    mov d2,d0
    mov 0x4f00,d1
    mov 256,a0
    jmp ep7hr_alloc_group

.global ep7dr_hr_group_bridge
ep7dr_hr_group_bridge:
    beq 1f
    jmp ep7hr_group_stock
1:
    mov 0x4f00,d0
    call ep7hr_group_query,[d2,d3],36
    jmp ep7hr_group_resume

.global ep7dr_hr_count_bridge
ep7dr_hr_count_bridge:
    mov (_ep7hr_capture_owner),d0
    cmp 0,d0
    beq 1f
    mov (0x6223cf84),a0
    cmp 0,a0
    beq 1f
    mov 8,d0
    movhu d0,(18,a0)
1:
    mov (0x6223e0a0),a0
    jmp ep7hr_count_resume

/* The request queue has eight slots, but other drives keep the stock limit. */
.global ep7dr_hr_pending_bridge
ep7dr_hr_pending_bridge:
    mov (_ep7hr_capture_owner),d1
    cmp 0,d1
    beq 1f
    cmp 8,d0
    bra 2f
1:
    cmp 4,d0
2:
    bcs 3f
    mov 1,d2
3:
    jmp ep7hr_pending_resume

.global ep7dr_hr_timer_bridge
ep7dr_hr_timer_bridge:
    cmp 0xf0d2,d0
    bne 1f
    mov (_ep7hr_capture_owner),a1
    cmp 0,a1
    beq 1f
    clr d0
    jmp ep7hr_timer_resume
1:
    call ep7hr_parameter,[d2,d3],12
    jmp ep7hr_timer_resume

/* The first native pixel-shift position is (0, 0, 0). Keep the sensor
 * there for each Rec frame while the hardware runs its normal take states. */
.global ep7dr_hr_sensor_offset_bridge
ep7dr_hr_sensor_offset_bridge:
    mov (_ep7hr_capture_owner),d0
    cmp 0,d0
    bne 1f
    add 0x601a9c3c,a1
    jmp ep7hr_sensor_offset_resume
1:
    mov 0x601a9c3c,a1
    jmp ep7hr_sensor_offset_resume

.global ep7dr_hr_release_bridge
ep7dr_hr_release_bridge:
    mov (_ep7hr_capture_owner),d1
    cmp 0,d1
    beq 2f
    movbu (0x6223dabc),d1
    cmp 4,d1
    bne 2f
    mov (0x6223cf78),d1
    cmp 8,d1
    bcs 2f
    cmp 17,d0
    bne 1f
    jmp ep7hr_release_skip
1:
    cmp 7,d0
    bne 2f
    mov (0x6223e340),a1
    jmp ep7hr_release_keep
2:
    cmp 17,d0
    beq 3f
    jmp ep7hr_release_other
3:
    movhu (0x6223e33c),d0
    jmp ep7hr_release_resume

.global ep7dr_hr_take_bridge
ep7dr_hr_take_bridge:
    save_volatile
    movbu (0x6223dabc),d0
    cmp 4,d0
    bne 1f
    call _ep7hr_frame_start,[],0
1:
    restore_volatile
    jmp ep7hr_take_entry

.global ep7dr_hr_record_complete_bridge
ep7dr_hr_record_complete_bridge:
    mov (716,a3),a0
    cmp 0,a0
    bne 1f
    mov (_ep7hr_capture_owner),d0
    cmp d0,a3
    beq 2f
    mov (0x61facd64),d0
    btst 0x4000,d0
    beq 1f
2:
    mov (0x61facd64),d0
    and -16385,d0
    mov d0,(0x61facd64)
    jmp ep7hr_record_complete_skip
1:
    call ep7hr_record_release,[d2,d3,a2,a3],36
    jmp ep7hr_record_complete_resume

/* A normal new still release uses the native recording-busy refusal while
 * the previous burst's record task has ownership of the recycled buffers. */
.global ep7dr_hr_busy_bridge
ep7dr_hr_busy_bridge:
    btst 1,(_ep7hr_writing)
    beq 1f
    mov 1,d0
    retf [],0
1:
    jmp ep7hr_stock_busy

.global ep7dr_hr_job_bridge
ep7dr_hr_job_bridge:
    save_volatile
    mov a2,d0
    mov a3,d1
    call _ep7hr_job_setup,[],0
    restore_volatile
    clr d0
    mov d0,(136,a2)
    jmp ep7hr_job_resume

.global ep7dr_hr_record_bridge
ep7dr_hr_record_bridge:
    save_volatile
    mov (48,sp),d0
    call _ep7hr_record_setup,[],0
    restore_volatile
    mov (8,sp),a3
    add 24053,a3
    jmp ep7hr_record_resume

.global ep7dr_hr_image_bridge
ep7dr_hr_image_bridge:
    save_volatile
    mov (56,sp),d0
    call _ep7hr_image_setup,[],0
    restore_volatile
    mov d3,a0
    clr d0
    movbu d0,(5535,a0)
    jmp ep7hr_image_resume

.global ep7dr_hr_file_bridge
ep7dr_hr_file_bridge:
    save_volatile
    mov (44,sp),d0
    mov (48,sp),d1
    call _ep7hr_file_request,[],0
    restore_volatile
    mov (12,sp),d0
    and -65536,d0
    jmp ep7hr_file_resume

.global _ep7hr_delay
_ep7hr_delay:
    add -4,sp
    call ep7hr_stock_delay,[d2,a2,a3],16
    ret [],4

.global _ep7hr_flash_is_up
_ep7hr_flash_is_up:
    add -4,sp
    call ep7hr_stock_flash_popup,[d2],28
    ret [],4

.global _ep7hr_pool_get
_ep7hr_pool_get:
    add -12,sp
    mov 1,d1
    mov d1,(4,sp)
    mov 910,d1
    mov d1,(8,sp)
    clr d1
    mov 3,a1
    mov 0x6053db1c,a0
    call ep7hr_stock_pool_get,[d2,d3,a2,a3],52
    mov d0,a0
    ret [],12

.global _ep7hr_pool_put
_ep7hr_pool_put:
    add -12,sp
    mov 1,d1
    mov d1,(4,sp)
    mov 911,d1
    mov d1,(8,sp)
    clr d1
    mov 3,a1
    mov 0x6053db1c,a0
    call ep7hr_stock_pool_put,[d2,d3,a2,a3],32
    ret [],12

.global _ep7hr_queue_status
_ep7hr_queue_status:
    mov d1,a0
    exth d0
    add -4,sp
    call ep7hr_stock_queue_status,[d2,d3,a2,a3],24
    ret [],4

.global _ep7hr_compress_start
_ep7hr_compress_start:
    mov d0,a0
    add -4,sp
    call ep7hr_stock_compress_start,[d2,d3,a2],16
    ret [],4

.global _ep7hr_compress_wait
_ep7hr_compress_wait:
    mov d0,a0
    mov d1,d0
    add -4,sp
    call ep7hr_stock_compress_wait,[d2,a2],20
    ret [],4

.global _ep7hr_dcf_path
_ep7hr_dcf_path:
    mov d0,a0
    mov d1,a1
    add -4,sp
    call ep7hr_stock_dcf_path,[d2,d3,a2,a3],72
    ret [],4

.global _ep7hr_open
_ep7hr_open:
    mov d0,a0
    mov d1,a1
    add -4,sp
    call ep7hr_stock_open,[],4
    mov a0,d0
    ret [],4

.global _ep7hr_close
_ep7hr_close:
    mov d0,a0
    add -4,sp
    call ep7hr_stock_close,[d2,a2,a3],16
    ret [],4

.global _ep7hr_write
_ep7hr_write:
    mov d0,a1
    mov d1,a0
    mov (12,sp),d0
    mov 1,d1
    add -4,sp
    call ep7hr_stock_write,[d2,d3,a2,a3],24
    ret [],4

.global _ep7hr_screen_orientation
_ep7hr_screen_orientation:
    add -4,sp
    call ep7hr_stock_orientation,[],0
    exthu d0
    ret [],4

.global _ep7hr_screen_begin
_ep7hr_screen_begin:
    add -4,sp
    call ep7hr_stock_screen_begin,[],4
    ret [],4

.global _ep7hr_screen_end
_ep7hr_screen_end:
    add -4,sp
    call ep7hr_stock_screen_end,[],4
    ret [],4

.global _ep7hr_screen_rect
_ep7hr_screen_rect:
    add -16,sp
    mov d0,a0
    mov d1,a1
    mov (28,sp),d0
    mov d0,(8,sp)
    mov 2,d0
    mov d0,(12,sp)
    mov (12,a1),d0
    mov d0,(4,sp)
    mov (a1),d0
    mov (4,a1),d1
    mov (8,a1),a1
    call ep7hr_stock_screen_rect,[d2,d3,a2,a3],92
    ret [],16

.global _ep7hr_screen_clear
_ep7hr_screen_clear:
    add -24,sp
    mov d0,a0
    mov d1,a1
    mov (8,a1),d0
    mov d0,(4,sp)
    mov (12,a1),d0
    mov d0,(8,sp)
    mov (4,a1),d0
    mov d0,(16,sp)
    mov 2,d0
    mov d0,(20,sp)
    mov (a1),d0
    mov d0,(12,sp)
    mov a0,a1
    mov 540,d1
    call ep7hr_stock_screen_copy,[d2,d3,a2,a3],108
    ret [],24

.section .rodata
.balign 4
ep7hr_pixel_shift_param:
    .short 0xf0c1, 1
    .long ep7hr_pixel_shift_value
ep7hr_pixel_shift_value:
    .byte 1
