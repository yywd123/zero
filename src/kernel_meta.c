#include <kernel_meta.h>
#include <kernel/log.h>

const char *g_load_option = NULL;

const char *kmeta_get_version_id(void) {
	return _KERNEL_VERSION_ID;
}

const char *kmeta_get_build_triple(void) {
	return BUILD_TRIPLE;
}

void kmeta_show_kernel_info(void) {
	printk("zero version '%s' (%s)\n", kmeta_get_version_id(),
								kmeta_get_build_triple());

	printk("kernel load option: [%s]\n", g_load_option);
}
