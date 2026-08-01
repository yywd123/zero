#pragma once

const char *kmeta_get_version_id(void);
const char *kmeta_get_build_triple(void);

extern const char *g_load_option;

void kmeta_show_kernel_info(void);

#include_next <kernel/meta.h>
