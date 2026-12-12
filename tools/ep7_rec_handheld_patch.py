"""Build-1100 High Res capture seams for the Rec 20 MP RAW overlay."""

from pathlib import Path
from struct import pack

from ep7_offline_candidate import BASE
from ep7_rec_hdr_patch import REC_OPTIONS


SOURCE = Path(__file__).resolve().parents[1] / 'prototypes' / 'ep7_rec_handheld'
BURST_FRAMES = 4
ASPECT_SIZES = ((5184, 3888), (5184, 3456), (5184, 2920), (3888, 3888),
                (4864, 3888), (4544, 3888), (4672, 3888), (5184, 3704), (2912, 3888))
LABEL_ROWS = (
    (0x611BB058, 0x611B6F68, 'label', 2051),  # Button Function value column, tree 1.
    (0x611C87C4, 0x611C465C, 'label', 2051),  # Button Function value column, tree 2.
    (0x611D798C, 0x611D7828, 'label', 2051),  # Function picker.
    (0x611D7C5C, 0x611D7828, 'help', 2412),
)
LABEL_TEXT = {
    'label': 'Handheld 20M',
    'help': 'Close flash. Press once for 20M.',
}


def label_source(_):
    source = ['.section .rodata', '.balign 4']
    for name, value in LABEL_TEXT.items():
        # 60df2589 clears 66 bytes. 60df2618 then widens every byte,
        # without a bound, so leave one UTF-16 unit for the terminator.
        if len(value.encode('ascii')) > 32 or '\0' in value:
            raise ValueError(f'{name} does not fit the native 33-unit text field')
        symbol = f'ep7dr_hr_{name}_bridge'
        source.extend((f'.global {symbol}', f'{symbol}:',
                       '.byte ' + ','.join(str(x) for x in value.encode('ascii') + b'\0'),
                       '.balign 4'))
    return '\n'.join(source) + '\n'


def configure(recipe, image):
    if image[0x604D6C98 - BASE:0x604D6CA0 - BASE] != pack('<4H', 0x8372, 0, 0x83C1, 0):
        raise ValueError('unexpected digital teleconverter properties')
    # Empty still-size slot 20. Use the existing large quality/allocation
    # profiles. The record bridge selects this slot only inside the JPEG job.
    jpeg_slot = 20
    recipe.defines.append(f'-DEP7HR_TELE_SIZE={jpeg_slot}')
    recipe.literals.append((0x6053E17C + jpeg_slot * 8, '00' * 8, '0000010002000300'))
    for index, size in enumerate(ASPECT_SIZES):
        for table, value in zip((0x6053DE1C, 0x6053DFCC), size):
            offset = table - BASE + 48 * index
            recipe.literals.append((BASE + offset + 2 * jpeg_slot, '0000', pack('<H', value // 2).hex()))
            if image[offset:offset + 2] != pack('<H', value):
                raise ValueError('unexpected native large still geometry')
    if image[0x601A9C3C - BASE:0x601A9C3C - BASE + 6] != bytes(6):
        raise ValueError('High Res position zero is not the stock neutral position')
    recipe.defines.append('-DEP7_REC_HANDHELD')
    recipe.defines.append(f'-DEP7HR_BURST_FRAMES={BURST_FRAMES}')
    recipe.asm_defines['ep7hr_burst_frames'] = BURST_FRAMES
    recipe.asm_defines['ep7rec_last_status'] = 27
    recipe.asm_defines['ep7hr_profile_enabled'] = 1
    recipe.asm_defines['ep7hr_ael_enabled'] = 1
    # Both descriptors enumerate the same immutable options. Each still has
    # its own setting and uses the stock button-specific dispatcher.
    if image[0x604CAE3C - BASE:0x604CAE54 - BASE] != pack('<12H', *REC_OPTIONS):
        raise ValueError('unexpected AEL/AFL option list')
    recipe.pointers.append((0x604CDA0C, '3cae4c60', 'rec_hdr_options'))
    recipe.literals.append((0x604CDA14, '1800', '1a00'))
    recipe.strategy = 'rec_handheld_raw'
    # 015 code1 ends at 0x600c8821. Both banks are loaded by the same
    # early copy. Keep a guard before using the larger code1 remainder.
    recipe.code_start = 0x600c8880
    recipe.extra_code = (0x60049000, ('camera.c', 'camera.s', 'raw_crop.c'))
    recipe.extra_sources += [(SOURCE / 'camera.c', ('-Os',)), (SOURCE / 'camera.s', ()),
                             (SOURCE / 'raw_crop.c', ('-Os', '-mno-mult-bug')),
                             (SOURCE / 'stack.c', ('-O3', '-mno-mult-bug')),
                             (SOURCE / 'progress.c', ('-Os',)), (SOURCE / 'profile.c', ('-Os',))]
    recipe.generated_assembly['handheld_labels.s'] = label_source
    recipe.native.update({
        'ep7hr_stock_session_finish': 0x602B4658,
        'ep7hr_session_resume': 0x602B36D3,
        'ep7hr_stock_requested': 0x602CC0FC,
        'ep7hr_stock_set_value': 0x602B0B20,
        'ep7hr_stock_jpeg_job': 0x603EBB09,
        'ep7hr_jpeg_job_resume': 0x603E608F,
        'ep7hr_stock_orf_job': 0x603F0D82,
        'ep7hr_orf_job_resume': 0x603F0D76,
        'ep7hr_stock_compress': 0x60BB33F8,
        'ep7hr_orf_start_resume': 0x603F0E3E,
        'ep7hr_stock_orf_serialize': 0x60300070,
        'ep7hr_orf_header_resume': 0x603F1AFC,
        'ep7hr_stock_memcpy': 0x47001052,
        'ep7hr_lookup_resume': 0x6005D935,
        'ep7hr_lookup_registry': 0x6005D947,
        'ep7hr_alloc_resume': 0x6029B5EC,
        'ep7hr_alloc_group': 0x6029B645,
        'ep7hr_group_stock': 0x6029BA8C,
        'ep7hr_group_query': 0x603DBD17,
        'ep7hr_group_resume': 0x6029BA7C,
        'ep7hr_count_resume': 0x602A4FD0,
        'ep7hr_pending_resume': 0x60298F38,
        'ep7hr_parameter': 0x6005E971,
        'ep7hr_timer_resume': 0x602A4861,
        'ep7hr_sensor_offset_resume': 0x601158D1,
        'ep7hr_release_skip': 0x602A34F1,
        'ep7hr_release_keep': 0x602A347C,
        'ep7hr_release_other': 0x602A3463,
        'ep7hr_release_resume': 0x602A3457,
        'ep7hr_take_entry': 0x602A0D95,
        'ep7hr_job_resume': 0x603E14F4,
        'ep7hr_stock_signal_time': 0x60031ED1,
        'ep7hr_stock_rec_send': 0x603DFA41,
        'ep7hr_image_send_still_resume': 0x603E5F4D,
        'ep7hr_image_send_alternate_resume': 0x603E5F71,
        'ep7hr_file_begin_resume': 0x603E4257,
        'ep7hr_stock_file_retire': 0x603E4B49,
        'ep7hr_file_end_resume': 0x603E4282,
        'ep7hr_done_event_resume': 0x6094253B,
        'ep7hr_stock_release_notice': 0x602C818C,
        'ep7hr_export_resume': 0x602C8064,
        'ep7hr_stock_open': 0x60634FBC,
        'ep7hr_stock_close': 0x60634FC5,
        'ep7hr_stock_write': 0x60635041,
        'ep7hr_review_resume': 0x6031D1BD,
        'ep7hr_review_skip': 0x6031D22F,
        'ep7hr_record_release': 0x609166E4,
        'ep7hr_record_complete_resume': 0x60942584,
        'ep7hr_record_complete_skip': 0x609425E4,
        'ep7hr_stock_delay': 0x600313EF,
        'ep7hr_stock_flash_popup': 0x602EF7D8,
        'ep7hr_stock_busy': 0x607699D5,
        'ep7hr_stock_pool_get': 0x603ECB42,
        'ep7hr_stock_pool_put': 0x603ECBE1,
        'ep7hr_stock_queue_status': 0x6003483E,
        'ep7hr_stock_dispatch': 0x60056716,
        'ep7hr_stock_orientation': 0x6006D157,
        'ep7hr_stock_screen_begin': 0x6079BAD5,
        'ep7hr_stock_screen_end': 0x6079BB4A,
        'ep7hr_stock_screen_present': 0x60D12F60,
        'ep7hr_stock_osd_update': 0x6079A69D,
        'ep7hr_stock_screen_rect': 0x60D129D0,
        'ep7hr_stock_screen_copy': 0x60D12ADF,
    })
    recipe.calls += [(0x60427CFB, 'dd766cc3ffc00c', 'hr_cached_pixel_shift', 0xc0, 12),
                     (0x60429B24, 'dd4d4ec3ffc00c', 'hr_cached_pixel_shift', 0xc0, 12),
                     (0x60935320, 'ddea6899ff0004', 'hr_judge', 0, 4),
                     (0x6094CAC9, 'dd0ccfe1ff0000', 'hr_busy', 0, 0),
                     (0x60055AA0, 'dd31c4fdff2008', 'hr_tick', 0x20, 8),
                     (0x60D13088, 'dd1576a8fff0b8', 'hr_screen_layer', 0xf0, 184),
                     (0x60D130BF, 'ddde75a8fff0b8', 'hr_screen_layer', 0xf0, 184)]
    recipe.jumps += [
        (0x602B36CE, 'cd8a0f0004', 'hr_session_finish'),
        (0x603E608A, 'cd7f5af028', 'hr_jpeg_job'),
        (0x603F0D71, 'cd1100f078', 'hr_orf_job'),
        (0x603F0E37, 'ddc1257c00e010', 'hr_orf_start'),
        (0x603F1AF5, 'dd7be5f0fff030', 'hr_orf_header'),
        (0x6005D92F, 'a500c816891d', 'hr_lookup'),
        (0x6029B5E6, 'a001c9049a00', 'hr_alloc'),
        (0x6029BA72, 'c91a00dda2021400c024', 'hr_group'),
        (0x602A4FCA, 'fca0a0e02362', 'hr_count'),
        (0x60298F32, 'a004c4048a01', 'hr_pending'),
        (0x602A485A, 'dd17a1dbffc00c', 'hr_timer'),
        (0x601158CB, 'fcd13c9c1a60', 'hr_sensor_offset'),
        (0x602A344D, 'a011c914fcac3ce32362', 'hr_release'),
        (0x603E14EF, '00fa128800', 'hr_job'),
        (0x603E5F48, 'cdf99aa014', 'hr_image_send_still'),
        (0x603E5F6C, 'cdd59aa014', 'hr_image_send_alternate'),
        (0x603E4252, 'f8bdc6803c', 'hr_file_begin'),
        (0x603E427C, '98cdcc08f018', 'hr_file_end'),
        (0x60942536, 'cff0f8fef0', 'hr_done_event'),
        (0x602C805F, 'cd2d01f024', 'hr_export'),
        (0x6031D1B7, 'fcacbe100460', 'hr_review'),
        (0x60942579, 'fa23cc02dd6741fdfff024', 'hr_record_complete'),
    ]
    recipe.pointers += [(0x6042D76C, '950d2a60', 'hr_take')]
    for site, table, name, old_id in LABEL_ROWS:
        if image[site - BASE:site - BASE + 12] != pack('<IHHI', 473, 4, old_id, table):
            raise ValueError(f'button function label differs at {site:#x}')
        recipe.literals.append((site + 4, pack('<HH', 4, old_id).hex(), pack('<HH', 5, 0).hex()))
        recipe.pointers.append((site + 8, pack('<I', table).hex(), 'hr_' + name))
    recipe.literals += [
        (0x602984E3, '2cbb004204fcdddcce2362800481', '807b4204fcdd48cf236285048008'),
        (0x6029850F, '8019', '8011'),
    ]
