#include <kernel/kobject.h>

static bool kobject_host_retire(kobject_t *object) {
	object->release(object);
	return true;
}

__attribute__((constructor)) static void kobject_host_init(void) {
	kobject_set_test_retire(kobject_host_retire);
}
