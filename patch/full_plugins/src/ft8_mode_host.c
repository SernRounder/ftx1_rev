#include "ft8_mode_api.h"

#define FT8_MODE_DECLARE(result, name, params, args) result name params;
FT8_MODE_IMPORTS(FT8_MODE_DECLARE, FT8_MODE_DECLARE)
#undef FT8_MODE_DECLARE

const struct ft8_mode_host ft8_mode_host = {
    .radio = &ft8_radio_api,
    .auto_options = &ft8_auto_options,
#define FT8_MODE_BIND(result, name, params, args) .name = name,
    FT8_MODE_IMPORTS(FT8_MODE_BIND, FT8_MODE_BIND)
#undef FT8_MODE_BIND
};

/* Fixed metadata used by the resident entry points and the VM. */
const struct ft8_arm_api ft8_arm_api __attribute__((section(".ft8_api"), used)) = {
    .magic = FT8_ARM_MAGIC,
    .version = FT8_ARM_VERSION,
    .work_bytes = FT8_ARM_WORK_BYTES,
    .stack_bytes = FT8_ARM_STACK_BYTES,
    .radio = &ft8_radio_api,
};
