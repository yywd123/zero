#include <kernel_meta.h>

#include <drv/serial.h>

#include <elf.h>

extern char __image_base, __image_end;
extern struct {
	Elf64_Nhdr nhdr;
	uint8_t data[1];
} __build_id;

uintptr_t kmeta_get_image_base(void) {
	return (uintptr_t)&__image_base;
}

uintptr_t kmeta_get_image_end(void) {
	return (uintptr_t)&__image_end;
}

const char *kmeta_get_version_id(void) {
	return _KERNEL_VERSION_ID;
}

const char *kmeta_get_build_triple(void) {
	return BUILD_TRIPLE;
}

void kmeta_get_build_id(const char **name, const uint8_t **desc,
												size_t *name_len, size_t *desc_len) {
	if(name) *name = (char *)&__build_id.data;

	if(desc)
		*desc = (uint8_t *)(char *)&__build_id.data[__build_id.nhdr.n_namesz];

	if(name_len) *name_len = __build_id.nhdr.n_namesz;

	if(desc_len) *desc_len = __build_id.nhdr.n_descsz;
}

void kmeta_show_kernel_info(void) {
	const char *build_id_name;
	const uint8_t *build_id_desc;
	size_t build_id_name_len;
	size_t build_id_desc_len;

	kmeta_get_build_id(&build_id_name, &build_id_desc, &build_id_name_len,
										 &build_id_desc_len);

	serial_printf("zero version '%s' (%s, ", kmeta_get_version_id(),
								kmeta_get_build_triple());
	for(uint32_t i = 0; i < build_id_name_len && build_id_name[i]; ++i)
		serial_printf("%c", build_id_name[i]);

	serial_printf(" build-id ");

	for(uint32_t i = 0; i < build_id_desc_len; ++i)
		serial_printf("%02x", build_id_desc[i]);
	serial_printf(")\n");
}
