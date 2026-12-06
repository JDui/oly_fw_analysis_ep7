"""Build-1100 High Res capture seams for the Rec 20 MP RAW overlay."""

from pathlib import Path
from struct import pack

from ep7_offline_candidate import BASE


SOURCE = Path(__file__).resolve().parents[1] / 'prototypes' / 'ep7_rec_handheld'
LABEL_ROWS = (
    (0x611BB058, 0x611B6F68, 'label', 2051),  # Button Function value column, tree 1.
    (0x611C87C4, 0x611C465C, 'label', 2051),  # Button Function value column, tree 2.
    (0x611D798C, 0x611D7828, 'label', 2051),  # Function picker.
    (0x611D7C5C, 0x611D7828, 'help', 2412),
)
LABEL_TEXT = {
    'label': 'Handheld 20M',
    'help': 'Press once to merge a 20M RAW.\r\nClose the flash.',
}


def label_source(_):
    source = ['.section .rodata', '.balign 4']
    for name, value in LABEL_TEXT.items():
        symbol = f'ep7dr_hr_{name}_bridge'
        source.extend((f'.global {symbol}', f'{symbol}:',
                       '.byte ' + ','.join(str(x) for x in value.encode('ascii') + b'\0'),
                       '.balign 4'))
    return '\n'.join(source) + '\n'


def configure(recipe, image):
    if image[0x601A9C3C - BASE:0x601A9C3C - BASE + 6] != bytes(6):
        raise ValueError('High Res position zero is not the stock neutral position')
    recipe.defines.append('-DEP7_REC_HANDHELD')
    recipe.asm_defines['ep7rec_last_status'] = 26
    recipe.strategy = 'rec_handheld_raw'
    recipe.extra_sources += [(SOURCE / 'camera.c', ('-Os',)), (SOURCE / 'camera.s', ()),
                             (SOURCE / 'stack.c', ()), (SOURCE / 'progress.c', ('-Os',))]
    recipe.generated_assembly['handheld_labels.s'] = label_source
    recipe.native.update({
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
        'ep7hr_record_resume': 0x603EC12D,
        'ep7hr_image_resume': 0x603E682E,
        'ep7hr_file_resume': 0x6062FC7F,
        'ep7hr_record_release': 0x609166E4,
        'ep7hr_record_complete_resume': 0x60942584,
        'ep7hr_record_complete_skip': 0x609425E4,
        'ep7hr_stock_delay': 0x600313EF,
        'ep7hr_stock_flash_popup': 0x602EF7D8,
        'ep7hr_stock_busy': 0x607699D5,
        'ep7hr_stock_pool_get': 0x603ECB42,
        'ep7hr_stock_pool_put': 0x603ECBE1,
        'ep7hr_stock_queue_status': 0x6003483E,
        'ep7hr_stock_compress_start': 0x60BB33F8,
        'ep7hr_stock_compress_wait': 0x60BB34DF,
        'ep7hr_stock_dcf_path': 0x60615EDF,
        'ep7hr_stock_open': 0x60634FBC,
        'ep7hr_stock_close': 0x60634FC5,
        'ep7hr_stock_write': 0x60635041,
        'ep7hr_stock_orientation': 0x6006D157,
        'ep7hr_stock_screen_begin': 0x6079BAD5,
        'ep7hr_stock_screen_end': 0x6079BB4A,
        'ep7hr_stock_screen_rect': 0x60D129D0,
        'ep7hr_stock_screen_copy': 0x60D12ADF,
    })
    recipe.calls += [(0x60427CFB, 'dd766cc3ffc00c', 'hr_cached_pixel_shift', 0xc0, 12),
                     (0x60429B24, 'dd4d4ec3ffc00c', 'hr_cached_pixel_shift', 0xc0, 12),
                     (0x60935320, 'ddea6899ff0004', 'hr_judge', 0, 4),
                     (0x6094CAC9, 'dd0ccfe1ff0000', 'hr_busy', 0, 0)]
    recipe.jumps += [
        (0x6005D92F, 'a500c816891d', 'hr_lookup'),
        (0x6029B5E6, 'a001c9049a00', 'hr_alloc'),
        (0x6029BA72, 'c91a00dda2021400c024', 'hr_group'),
        (0x602A4FCA, 'fca0a0e02362', 'hr_count'),
        (0x60298F32, 'a004c4048a01', 'hr_pending'),
        (0x602A485A, 'dd17a1dbffc00c', 'hr_timer'),
        (0x601158CB, 'fcd13c9c1a60', 'hr_sensor_offset'),
        (0x602A344D, 'a011c914fcac3ce32362', 'hr_release'),
        (0x603E14EF, '00fa128800', 'hr_job'),
        (0x603EC127, '5f08fad3f55d', 'hr_record'),
        (0x603E6827, 'f1ec00fa509f15', 'hr_image'),
        (0x6062FC77, '580cfce00000ffff', 'hr_file'),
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
