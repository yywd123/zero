#include <kernel/device_test_backend.h>

#ifdef ZERO_HOST_TEST

static device_test_backend_t test_backend;

void device_test_backend_set(const device_test_backend_t *backend) {
	test_backend = backend ? *backend : (device_test_backend_t){0};
}

const device_test_backend_t *device_test_backend_get(void) {
	return &test_backend;
}

#endif
