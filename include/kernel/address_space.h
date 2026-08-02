#pragma once

#include <zero/abi.h>
#include <kernel/paging.h>
#include <utils/atomic.h>
#include <utils/list.h>
#include <utils/lock.h>

typedef enum {
	ADDRESS_SPACE_ACTIVE,
	ADDRESS_SPACE_DRAINING,
	ADDRESS_SPACE_QUIESCENT,
	ADDRESS_SPACE_DEAD,
} address_space_state_t;

struct process;
typedef struct process process_t;

typedef struct address_space {
	volatile uint32_t active_refs;
	volatile uint32_t user_return_gate;
	ranked_spinlock_t lifecycle_lock;
	pgd_t *pgd;
	ranked_spinlock_t page_table_lock;
	list_node_t mappings;
	uint64_t identity;
	ranked_spinlock_t futex_range_lock;
	list_node_t futex_waiters;
	uint32_t futex_waiter_count;
	process_t *owner;
	volatile uint32_t state;
} address_space_t;

#define USER_VADDR_MIN ZERO_USER_VADDR_MIN
#define USER_VADDR_MAX ZERO_USER_VADDR_MAX

static_assert(offsetof(address_space_t, active_refs) == 0);
static_assert(offsetof(address_space_t, user_return_gate) == 4);

static inline address_space_state_t address_space_state_load(
		const address_space_t *address_space) {
	return (address_space_state_t)atomic_load(&address_space->state,
		ATOMIC_ACQUIRE);
}

int address_space_identity_allocate(uint64_t *out_identity);
/* 只检查数值范围，不检查页表 presence 或权限。 */
bool address_space_user_range_allowed(uintptr_t vaddr, size_t size);
void address_space_begin_drain(address_space_t *address_space,
	bool was_process_active);
void address_space_terminate_futex_waiters(address_space_t *address_space);
bool address_space_mark_quiescent(address_space_t *address_space);
bool address_space_try_reserve_active(address_space_t *address_space);
bool address_space_try_reserve_operation(address_space_t *address_space);
void address_space_release_active(address_space_t *address_space);
bool address_space_try_reserve_user_return(address_space_t *address_space);
void address_space_release_user_return(address_space_t *address_space);
void address_space_exclude_user_return(address_space_t *address_space);
void address_space_allow_user_return(address_space_t *address_space);

bool address_space_user_access_ok(address_space_t *address_space,
	uintptr_t vaddr, uint32_t access);
bool address_space_user_stack_range_ok(address_space_t *address_space,
	uintptr_t vaddr, size_t size);
int address_space_translate(address_space_t *address_space, uintptr_t vaddr,
	uintptr_t *out_paddr);
bool address_space_user_access_ok_under_active_ref(
	address_space_t *address_space, uintptr_t vaddr, uint32_t access);
bool address_space_user_stack_range_ok_under_active_ref(
	address_space_t *address_space, uintptr_t vaddr, size_t size);

typedef struct address_space_user_range_reservation {
	address_space_t *address_space;
	uintptr_t vaddr;
	size_t size;
	bool active;
} address_space_user_range_reservation_t;

typedef struct address_space_user_range {
	uintptr_t vaddr;
	size_t size;
} address_space_user_range_t;

int address_space_user_range_stabilize(address_space_t *address_space,
	uintptr_t vaddr, size_t size, uint32_t access,
	address_space_user_range_reservation_t *reservation);
/* Validate multiple ranges while holding one user-return writer reservation. */
int address_space_user_ranges_stabilize(address_space_t *address_space,
	const address_space_user_range_t *ranges, size_t range_count,
	uint32_t access, address_space_user_range_reservation_t *reservation);
void address_space_user_range_release(
	address_space_user_range_reservation_t *reservation);

#ifdef ZERO_HOST_TEST
typedef struct address_space_test_user_range_backend {
	int (*stabilize)(address_space_t *address_space, uintptr_t vaddr,
		size_t size, uint32_t access,
		address_space_user_range_reservation_t *reservation);
	void (*release)(address_space_user_range_reservation_t *reservation);
} address_space_test_user_range_backend_t;
void address_space_set_test_user_range_backend(
	const address_space_test_user_range_backend_t *backend);
#endif
