#include <kernel/meta.h>
#include <kernel/log.h>

#include <utils/memutils.h>

const char *g_load_option = NULL;

const char *kmeta_get_version_id(void) {
	return _KERNEL_VERSION_ID;
}

const char *kmeta_get_build_triple(void) {
	return BUILD_TRIPLE;
}

extern const uint8_t __gnu_build_id_start[];
extern const uint8_t __gnu_build_id_end[];

bool kmeta_get_gnu_build_id(const uint8_t **out_data, size_t *out_size) {
	if(!out_data || !out_size) return false;
	*out_data = NULL;
	*out_size = 0;
	const uint8_t *note = __gnu_build_id_start;
	size_t size = (size_t)(__gnu_build_id_end - __gnu_build_id_start);
	if(size < 16) return false;
	uint32_t namesz = 0;
	uint32_t descsz = 0;
	uint32_t type = 0;
	memcpy(&namesz, note, sizeof(namesz));
	memcpy(&descsz, note + 4, sizeof(descsz));
	memcpy(&type, note + 8, sizeof(type));
	if(type != 3 || namesz != 4 || descsz == 0) return false;
	size_t name_end = 12 + ((namesz + 3U) & ~3U);
	size_t desc_end = name_end + ((descsz + 3U) & ~3U);
	if(desc_end > size || memcmp(note + 12, "GNU", 4) != 0) return false;
	*out_data = note + name_end;
	*out_size = descsz;
	return true;
}
