#pragma once

uintptr_t kmeta_get_image_base(void);
uintptr_t kmeta_get_image_end(void);

const char *kmeta_get_version_id(void);
const char *kmeta_get_build_triple(void);
void kmeta_get_build_id(const char **name, const uint8_t **desc,
												size_t *name_len, size_t *desc_len);

void kmeta_show_kernel_info(void);