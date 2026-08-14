#pragma once

const char *kmeta_get_version_id(void);
const char *kmeta_get_build_triple(void);
bool kmeta_get_gnu_build_id(const uint8_t **out_data, size_t *out_size);

extern const char *g_load_option;

#include_next <kernel/meta.h>
