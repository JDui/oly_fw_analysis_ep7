/* SPDX-License-Identifier: Apache-2.0
 * E-P7 1.1 High Res capture/record seams adapted from Caduceus high_res
 * (Copyright 2026 cakelesscoder), see NOTICE.
 */
.text

/* Finish the first bank recall before resetting digital telephoto. This
 * latch lives in boot-cleared RAM, outside the per-burst state. Consume it
 * even on a normal 1x start so later mode changes leave the user's choice
 * alone. The stock epilogue discards D0 and restores all saved registers. */
.section .bss
.balign 4
.Lzoom_checked:
    .space 4
.text
.global ep7dr_hr_session_finish_bridge
ep7dr_hr_session_finish_bridge:
    call ep7hr_stock_session_finish,[],4
    mov (0xa272e420),d0
    btst 4,d0
    beq .Lzoom_done
    mov (.Lzoom_checked),d0
    cmp 0,d0
    bne .Lzoom_done
    mov (0x62253598),a0
    cmp 0,a0
    beq .Lzoom_done
    call ep7rec_native_settings_inhibit,[],0
    cmp 0,d0
    bne .Lzoom_done
    mov 1,d0
    mov d0,(.Lzoom_checked)
    mov 34,d0
    call ep7rec_native_get,[],4
    cmp 1,d0
    beq .Lzoom_reset
    /* A shooting mode can temporarily mask a saved ON setting. */
    mov 34,d0
    call ep7hr_stock_requested,[],4
    cmp 1,d0
    bne .Lzoom_done
.Lzoom_reset:
    /* Update requested and effective values together, including the
     * dependent percentage normally derived by 602b4d18. */
    mov 34,d0
    clr d1
    call ep7hr_stock_set_value,[d2,d3],12
    mov 33,d0
    mov 100,d1
    call ep7hr_stock_set_value,[d2,d3],12
.Lzoom_done:
    jmp ep7hr_session_resume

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

/* The JPEG subjob has now restored the selected size, even for RAW+JPEG.
 * Keep the override private to this invocation, including error returns. */
.global ep7dr_hr_jpeg_job_bridge
ep7dr_hr_jpeg_job_bridge:
    add -20,sp
    mov a3,d0
    mov sp,a0
    add 16,a0
    mov a0,d1
    call _ep7hr_jpeg_size,[],0
    mov d0,(12,sp)
    mov a3,a0
    call ep7hr_stock_jpeg_job,[d2,d3,a2,a3],40
    mov (12,sp),a1
    cmp 0,a1
    beq 1f
    movhu (16,sp),d1
    movhu d1,(a1)
1:
    add 20,sp
    jmp ep7hr_jpeg_job_resume

/* 603f0d71 is the sole caller of the still ORF worker. Keep its private
 * crop context at +12 above the native 120-byte frame, through compression,
 * fallback copy and header generation. All exits retire the temporary pool. */
.global ep7dr_hr_orf_job_bridge
ep7dr_hr_orf_job_bridge:
    add -28,sp
    clr d0
    mov d0,(12,sp)
    mov d0,(16,sp)
    call ep7hr_stock_orf_job,[d2,d3,a2,a3],120
    mov (12,sp),d0
    cmp 0,d0
    beq 1f
    call _ep7hr_pool_put,[],0
1:
    add 28,sp
    jmp ep7hr_orf_job_resume

.global ep7dr_hr_orf_start_bridge
ep7dr_hr_orf_start_bridge:
    mov a0,d1
    mov sp,a0
    mov a0,d0
    add 132,d0
    add -16,sp
    mov a3,(12,sp)
    call _ep7crop_prepare,[],0
    add 16,sp
    mov (12,sp),a0
    call ep7hr_stock_compress,[d2,d3,a2],16
    jmp ep7hr_orf_start_resume

.global ep7dr_hr_orf_header_bridge
ep7dr_hr_orf_header_bridge:
    /* 603f1052 adds 16 and 603f10a7 reserves another 948 bytes. */
    mov a0,d1
    mov sp,a0
    mov a0,d0
    add 1096,d0
    add -16,sp
    mov a1,(12,sp)
    call _ep7crop_header,[],0
    add 16,sp
    jmp ep7hr_orf_header_resume

.global _ep7crop_serialize
_ep7crop_serialize:
    mov d0,a0
    mov d1,a1
    add -4,sp
    call ep7hr_stock_orf_serialize,[d2,d3,a2,a3],48
    ret [],4

.global _ep7crop_copy
_ep7crop_copy:
    mov d0,a0
    mov d1,a1
    mov (12,sp),d0
    add -4,sp
    call ep7hr_stock_memcpy,[d2,d3,a2,a3],28
    ret [],4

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
    mov ep7hr_burst_frames,d0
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
    cmp ep7hr_burst_frames,d0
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
    cmp ep7hr_burst_frames,d1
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
    /* A late completion can arrive after the final take cleared PIXSHIFT
     * and standby released the owner. There is still no controller to free. */
    mov (0x61facd64),d0
    btst 0x4000,d0
    beq 2f
    and -16385,d0
    mov d0,(0x61facd64)
2:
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

/* CPU 0's native timer interrupt already signals one scheduler tick here.
 * The stock call consumes no argument registers. */
.global ep7dr_hr_tick_bridge
ep7dr_hr_tick_bridge:
    mov (_ep7hr_clock_ticks),d0
    inc d0
    mov d0,(_ep7hr_clock_ticks)
    jmp ep7hr_stock_signal_time

.macro profile_queue suffix
.global ep7dr_hr_image_send_\suffix\()_bridge
ep7dr_hr_image_send_\suffix\()_bridge:
    save_volatile
    mov a0,d0
    call _ep7hr_profile_image_end,[],0
    restore_volatile
    call ep7hr_stock_rec_send,[d2,a2],20
    jmp ep7hr_image_send_\suffix\()_resume
.endm
profile_queue still
profile_queue alternate

.global ep7dr_hr_file_begin_bridge
ep7dr_hr_file_begin_bridge:
    save_volatile
    mov a2,d0
    call _ep7hr_profile_file_begin,[],0
    restore_volatile
    movhu (198,sp),d1
    mov 60,d0
    jmp ep7hr_file_begin_resume

.global ep7dr_hr_file_end_bridge
ep7dr_hr_file_end_bridge:
    save_volatile
    mov a2,d0
    call _ep7hr_profile_file_end,[],0
    restore_volatile
    mov a2,a0
    call ep7hr_stock_file_retire,[d2,d3,a2,a3],24
    jmp ep7hr_file_end_resume

.global ep7dr_hr_done_event_bridge
ep7dr_hr_done_event_bridge:
    save_volatile
    mov a0,d0
    call _ep7hr_profile_record_done,[],0
    restore_volatile
    movm [d2,d3,a2,a3],(sp)
    add -16,sp
    jmp ep7hr_done_event_resume

/* HLS_EVENT can use the card independently of either record task. Export an
 * already finished sample at the user's next physical half-press. */
.global ep7dr_hr_export_bridge
ep7dr_hr_export_bridge:
    save_volatile
    mov (48,sp),d0
    cmp 0x02000100,d0
    bne 1f
    call _ep7hr_profile_export,[],0
1:
    restore_volatile
    call ep7hr_stock_release_notice,[d2,d3,a2,a3],36
    jmp ep7hr_export_resume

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

.global ep7dr_hr_review_bridge
ep7dr_hr_review_bridge:
    mov (_ep7hr_capture_owner),d0
    cmp 0,d0
    bne 1f
    btst 1,(_ep7hr_writing)
    bne 1f
    save_volatile
    call _ep7hr_pending_record,[],0
    cmp 0,d0
    bne 2f
    restore_volatile
    movhu (0x600410be),d0
    jmp ep7hr_review_resume
2:
    restore_volatile
1:
    jmp ep7hr_review_skip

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

/* The stock task-level call runs this entry on the selected CPU. Its
 * argument is a generation and band number, so a delayed request can expire. */
.global _ep7hr_dispatch
_ep7hr_dispatch:
    add -4,sp
    mov d1,a1
    mov ep7hr_worker_entry,a0
    call ep7hr_stock_dispatch,[d2,d3,a2,a3],56
    ret [],4

ep7hr_worker_entry:
    movm [d2,d3,a2,a3],(sp)
    add -4,sp
    mov a0,d0
    call _ep7hr_worker_run,[],0
    add 4,sp
    movm (sp),[d2,d3,a2,a3]
    rets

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

/* drawOsdEnd flushes draw commands, but does not select the LCD planes.
 * Present the current front buffer without flipping the GUI's back index. */
.global _ep7hr_screen_present
_ep7hr_screen_present:
    add -4,sp
    mov 1,d0
    call ep7hr_stock_screen_present,[d2,a2],88
    ret [],4

/* The display descriptor is local to gpiUpdateDisplay. Keep its selected
 * layer 2 resident while a progress bar is active, including blackout
 * presents. The native layer mask and display mode keep their stock values. */
.global ep7dr_hr_screen_layer_bridge
ep7dr_hr_screen_layer_bridge:
    mov (_ep7hr_progress_active),d0
    cmp 0,d0
    beq 1f
    mov (36,a0),d0
    cmp 0,d0
    bne 1f
    movbu (-2,a0),d0
    and 1,d0
    asl2 d0
    mov 0x6246aab8,a1
    mov (d0,a1),d0
    mov d0,(36,a0)
1:
    jmp ep7hr_stock_osd_update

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
