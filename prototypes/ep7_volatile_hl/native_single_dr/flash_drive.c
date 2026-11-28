#include <stdint.h>

struct drive_condition {
    uint16_t setting, value;
    uint32_t getter;
};

struct drive_mapping {
    uint16_t before, after;
};

struct drive_rule {
    const struct drive_condition *conditions;
    uint16_t condition_count, condition_flags;
    const struct drive_mapping *mapping;
    uint16_t mapping_count, mapping_flags;
};

_Static_assert(sizeof(struct drive_rule) == 16, "drive rule layout");

#include "flash_drive_rules.inc"
