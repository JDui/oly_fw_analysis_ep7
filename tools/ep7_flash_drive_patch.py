"""Add the built-in-flash restriction to the native build-1100 drive rules."""

from struct import Struct, pack

from ep7_offline_candidate import BASE


DRIVE_RULES = 0x6045EB9C
STOCK_RULES = 0x604400E4
STOCK_RULE_COUNT = 57
BUILT_IN_FLASH_POPUP = 3292
ANTI_SHOCK_SINGLE = 12
SILENT_DRIVES = frozenset(range(30, 36))
RULE = Struct('<IHHIHH')
CONDITION = Struct('<HHI')
MAPPING = Struct('<HH')


def target_rules(image):
    descriptor = pack('<HHIHHII', 3281, 3200, STOCK_RULES, STOCK_RULE_COUNT, 0, 0, 0)
    if image[DRIVE_RULES - BASE:DRIVE_RULES - BASE + len(descriptor)] != descriptor:
        raise ValueError('stock drive restriction descriptor differs')

    # The first matching rule wins. Put the popup variant immediately ahead
    # of its stock rule, preserving all other conditions and their precedence.
    lines = ['/* Generated from the native drive restriction table. */']
    rows = []
    mappings = {}
    for index in range(STOCK_RULE_COUNT):
        condition, condition_count, condition_flags, mapping, count, mapping_flags = (
            RULE.unpack_from(image, STOCK_RULES - BASE + index * RULE.size)
        )
        stock_row = (f'    {{(const void *)0x{condition:08x}u, {condition_count}, '
                     f'{condition_flags}, (const void *)0x{mapping:08x}u, {count}, '
                     f'{mapping_flags}}},')
        pairs = tuple(MAPPING.unpack_from(image, mapping - BASE + i * MAPPING.size)
                      for i in range(count))
        if any(after in SILENT_DRIVES for _, after in pairs):
            flash_pairs = tuple((before, ANTI_SHOCK_SINGLE if after in SILENT_DRIVES else after)
                                for before, after in pairs)
            if flash_pairs not in mappings:
                name = f'flash_mapping_{index}'
                mappings[flash_pairs] = name
                lines.append(f'static const struct drive_mapping {name}[] = {{')
                lines.extend(f'    {{{before}, {after}}},' for before, after in flash_pairs)
                lines.append('};')
            name = f'flash_conditions_{index}'
            lines.append(f'static const struct drive_condition {name}[] = {{')
            lines.append(f'    {{{BUILT_IN_FLASH_POPUP}, 1, 0}},')
            for i in range(condition_count):
                setting, value, getter = CONDITION.unpack_from(
                    image, condition - BASE + i * CONDITION.size
                )
                lines.append(f'    {{{setting}, {value}, 0x{getter:08x}u}},')
            lines.append('};')
            rows.append(f'    {{{name}, {condition_count + 1}, {condition_flags}, '
                        f'{mappings[flash_pairs]}, {count}, {mapping_flags}}},')
        rows.append(stock_row)

    lines.append('const struct drive_rule flash_drive_rules[] '
                 '__asm__("ep7dr_flash_drive_rules_bridge") = {')
    return '\n'.join([*lines, *rows, '};', '']), len(rows)


def configure(recipe, image):
    source, rule_count = target_rules(image)
    recipe.modules += ('flash_drive',)
    recipe.generated_headers['flash_drive_rules.inc'] = lambda _: source
    recipe.strategy = 'rec_hdr_flash_drive'
    recipe.pointers += [(DRIVE_RULES + 4, pack('<I', STOCK_RULES).hex(), 'flash_drive_rules')]
    recipe.literals += [(DRIVE_RULES + 8, pack('<H', STOCK_RULE_COUNT).hex(),
                         pack('<H', rule_count).hex())]
