#include <kernel/kobject.h>
#include <zero/device_v1/abi.h>

#include "test.h"

bool device_v1_abi_test(void) {
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_SNAPSHOT == 40);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_PROPOSE == 41);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_ACCEPT == 42);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_RESOURCE_DERIVE == 43);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_READ == 44);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_WRITE == 45);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_WAIT == 46);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_ACK == 47);
	TEST_CHECK(SYSCALL_SYNTHETIC_DEVICE_REVOKE == 48);
	TEST_CHECK(SYSCALL_DEVICE_PIO_READ == 49);
	TEST_CHECK(SYSCALL_DEVICE_PIO_WRITE == 50);
	TEST_CHECK(SYSCALL_DEVICE_MMIO_MAP == 51);
	TEST_CHECK(SYSCALL_DEVICE_MMIO_UNMAP == 52);
	TEST_CHECK(SYSCALL_DEVICE_IRQ_ARM == 53);
	TEST_CHECK(SYSCALL_DEVICE_IRQ_WAIT == 54);
	TEST_CHECK(SYSCALL_DEVICE_IRQ_ACK_AND_UNMASK == 55);
	TEST_CHECK(SYSCALL_DEVICE_IRQ_MASK == 56);
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_READ == BIT(43));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_WRITE == BIT(44));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_WAIT == BIT(45));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_ACK == BIT(46));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_MANAGER_SNAPSHOT == BIT(47));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_MANAGER_PROPOSE == BIT(48));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_MANAGER_ACCEPT == BIT(49));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_CLAIM_DERIVE == BIT(50));
	TEST_CHECK(CAP_RIGHT_SYNTHETIC_CLAIM_REVOKE == BIT(51));
	TEST_CHECK(CAP_RIGHT_DEVICE_PIO_READ == BIT(52));
	TEST_CHECK(CAP_RIGHT_DEVICE_PIO_WRITE == BIT(53));
	TEST_CHECK(CAP_RIGHT_DEVICE_MMIO_MAP == BIT(54));
	TEST_CHECK(CAP_RIGHT_DEVICE_MMIO_UNMAP == BIT(55));
	TEST_CHECK(CAP_RIGHT_DEVICE_IRQ_ARM == BIT(56));
	TEST_CHECK(CAP_RIGHT_DEVICE_IRQ_WAIT == BIT(57));
	TEST_CHECK(CAP_RIGHT_DEVICE_IRQ_ACK_AND_UNMASK == BIT(58));
	TEST_CHECK(CAP_RIGHT_DEVICE_IRQ_MASK == BIT(59));
	TEST_CHECK(KOBJECT_TYPE_SYNTHETIC_DEVICE_MANAGER == 8);
	TEST_CHECK(KOBJECT_TYPE_SYNTHETIC_DEVICE_CLAIM == 9);
	TEST_CHECK(KOBJECT_TYPE_SYNTHETIC_DEVICE_RESOURCE == 10);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_MMIO_RESOURCE == 11);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_MMIO_MAPPING == 12);
	TEST_CHECK(KOBJECT_TYPE_SYNTHETIC_DEVICE_PROPOSAL == 13);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_IRQ_RESOURCE == 14);
	TEST_CHECK(sizeof(syscall_synthetic_device_snapshot_descriptor_t) == 88);
	TEST_CHECK(offsetof(syscall_synthetic_device_snapshot_descriptor_t,
		device_identity) == 24);
	TEST_CHECK(sizeof(syscall_synthetic_device_propose_descriptor_t) == 1120);
	TEST_CHECK(offsetof(syscall_synthetic_device_propose_descriptor_t,
		proposal_handle) == 40);
	TEST_CHECK(offsetof(syscall_synthetic_device_propose_descriptor_t,
		proposal) == 48);
	TEST_CHECK(sizeof(syscall_synthetic_device_accept_descriptor_t) == 40);
	TEST_CHECK(sizeof(syscall_synthetic_device_resource_derive_descriptor_t) == 80);
	TEST_CHECK(sizeof(syscall_synthetic_device_register_descriptor_t) == 32);
	TEST_CHECK(offsetof(syscall_synthetic_device_register_descriptor_t, value) == 16);
	TEST_CHECK(sizeof(syscall_synthetic_device_wait_descriptor_t) == 48);
	TEST_CHECK(sizeof(syscall_device_irq_wait_descriptor_t) == 48);
	TEST_CHECK(sizeof(syscall_device_mmio_map_descriptor_t) == 56);
	TEST_CHECK(offsetof(syscall_synthetic_device_accept_descriptor_t,
		proposal_handle) == 32);
	TEST_CHECK(offsetof(syscall_synthetic_device_resource_derive_descriptor_t,
		resource_identity) == 24);
	TEST_CHECK(offsetof(syscall_synthetic_device_wait_descriptor_t,
		deadline_ns) == 16);
	TEST_CHECK(offsetof(syscall_synthetic_device_wait_descriptor_t,
		notification_sequence) == 32);
	TEST_CHECK(offsetof(syscall_device_irq_wait_descriptor_t, sequence) == 32);
	TEST_CHECK(offsetof(syscall_device_mmio_map_descriptor_t, rights) == 40);
	return true;
}
