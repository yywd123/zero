#include <kernel/meta.h>
#include <kernel/log.h>

const char *g_load_option = NULL;

const char *kmeta_get_version_id(void) {
	return _KERNEL_VERSION_ID;
}

const char *kmeta_get_build_triple(void) {
	return BUILD_TRIPLE;
}
