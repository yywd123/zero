#pragma once

const char *kmeta_get_version_id(void);
const char *kmeta_get_build_triple(void);

extern const char *g_load_option;

#include_next <kernel/meta.h>
