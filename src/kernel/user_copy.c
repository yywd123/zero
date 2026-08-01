#include <kernel/user_copy.h>

#include <kernel/cpu.h>
#include <kernel/sched.h>

#include <mm/memory_object.h>

extern int arch_copy_from_user_unchecked(void *destination,
	const void *source, size_t size);
extern int arch_copy_to_user_unchecked(void *destination,
	const void *source, size_t size);

#ifdef ZERO_HOST_TEST
static user_copy_test_backend_t test_backend;

void user_copy_set_test_backend(const user_copy_test_backend_t *backend) {
	test_backend = backend ? *backend : (user_copy_test_backend_t){0};
}
#endif

int copy_from_user(void *destination, const void *source, size_t size) {
	if(size == 0) return 0;
	if(!destination || !source) return -EFAULT;
#ifdef ZERO_HOST_TEST
	if(test_backend.copy_from)
		return test_backend.copy_from(destination, source, size);
#endif
	thread_t *thread = per_cpu->current_thread;
	if(!thread || !thread->process
			|| !address_space_user_range_allowed((uintptr_t)source, size))
		return -EFAULT;

	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&per_cpu->user_copy_state, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected != 0) return -EFAULT;
		expected = 0;
	}
	per_cpu->user_copy_source_begin = (uintptr_t)source;
	per_cpu->user_copy_source_end = (uintptr_t)source + size;
	atomic_store(&per_cpu->user_copy_state, 2, ATOMIC_RELEASE);

	int ret = arch_copy_from_user_unchecked(destination, source, size);
	atomic_store(&per_cpu->user_copy_state, 0, ATOMIC_RELEASE);
	return ret;
}

int copy_to_user(void *destination, const void *source, size_t size) {
	if(size == 0) return 0;
	if(!destination || !source) return -EFAULT;
#ifdef ZERO_HOST_TEST
	if(test_backend.copy_to)
		return test_backend.copy_to(destination, source, size);
#endif
	thread_t *thread = per_cpu->current_thread;
	if(!thread || !thread->process
			|| !address_space_user_range_allowed((uintptr_t)destination, size))
		return -EFAULT;

	uint32_t expected = 0;
	while(!atomic_compare_exchange_weak(&per_cpu->user_copy_state, &expected, 1,
			ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
		if(expected != 0) return -EFAULT;
		expected = 0;
	}
	per_cpu->user_copy_source_begin = (uintptr_t)destination;
	per_cpu->user_copy_source_end = (uintptr_t)destination + size;
	atomic_store(&per_cpu->user_copy_state, 2, ATOMIC_RELEASE);

	int ret = arch_copy_to_user_unchecked(destination, source, size);
	atomic_store(&per_cpu->user_copy_state, 0, ATOMIC_RELEASE);
	return ret;
}
