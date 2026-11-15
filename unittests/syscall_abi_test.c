#include <kernel/syscall.h>
#include <zero/experimental/call.h>
#include <zero/experimental/device.h>
#include <zero/experimental/resource_grant.h>
#include <zero/experimental/endpoint.h>
#include <service/experimental/serial.h>
#include <zero/experimental/memory_slice.h>
#include <zero/experimental/pci_window.h>
#include <zero/experimental/wait.h>

#include "test.h"

bool syscall_abi_test(void) {
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH == 2);
	TEST_CHECK(sizeof(zero_experimental_device_identity_t) == 16);
	TEST_CHECK(alignof(zero_experimental_device_identity_t) == 8);
	TEST_CHECK(sizeof(zero_experimental_device_record_header_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_record_header_t, type) == 0);
	TEST_CHECK(offsetof(zero_experimental_device_record_header_t, flags) == 2);
	TEST_CHECK(offsetof(zero_experimental_device_record_header_t, size) == 4);
	TEST_CHECK(sizeof(zero_experimental_device_mmio_map_request_t) == 64);
	TEST_CHECK(alignof(zero_experimental_device_mmio_map_request_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_mmio_map_request_t, epoch) == 4);
	TEST_CHECK(offsetof(zero_experimental_device_mmio_map_request_t,
		resource_offset) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_mmio_map_request_t,
		request_identity) == 32);
	TEST_CHECK(offsetof(zero_experimental_device_mmio_map_request_t,
		protections) == 48);
	TEST_CHECK(sizeof(zero_experimental_device_irq_delivery_t) == 64);
	TEST_CHECK(alignof(zero_experimental_device_irq_delivery_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_irq_delivery_t,
		delivery_identity) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_irq_delivery_t,
		resource_epoch) == 24);
	TEST_CHECK(offsetof(zero_experimental_device_irq_delivery_t,
		delivery_sequence) == 32);
	TEST_CHECK(offsetof(zero_experimental_device_irq_delivery_t,
		timestamp_ns) == 48);
	TEST_CHECK(sizeof(zero_experimental_device_irq_wait_request_t) == 48);
	TEST_CHECK(alignof(zero_experimental_device_irq_wait_request_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_irq_wait_request_t,
		deadline_ns) == 8);
	TEST_CHECK(offsetof(zero_experimental_device_irq_wait_request_t,
		wait_token) == 16);
	TEST_CHECK(offsetof(zero_experimental_device_irq_wait_request_t,
		reserved1) == 32);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_MASK == 3);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_OVERFLOW == 4);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE == 96);
	TEST_CHECK(sizeof(zero_experimental_construction_thread_create_request_t)
		== 96);
	TEST_CHECK(alignof(zero_experimental_construction_thread_create_request_t)
		== 8);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		size) == 0);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		version) == 4);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		flags) == 6);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		reserved0) == 8);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		process) == 16);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		instruction_pointer) == 24);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		stack_pointer) == 32);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		stack_base) == 40);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		stack_size) == 48);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		rights) == 56);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		capability_flags) == 64);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		reserved1) == 68);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		initial_argument0) == 72);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		initial_argument1) == 80);
	TEST_CHECK(offsetof(zero_experimental_construction_thread_create_request_t,
		fs_base) == 88);

	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_ACTIVE == 2);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_TERMINATING == 3);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED == 4);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE == 2);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING == 3);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_BLOCKED == 4);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED == 5);
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED == 6);

	TEST_CHECK(SYSCALL_DEBUG_WRITE == 0x7f000b00);
	TEST_CHECK(SYSCALL_CAP_CLOSE == 0x7f000700);
	TEST_CHECK(SYSCALL_MEMORY_CREATE == 0x7f000800);
	TEST_CHECK(SYSCALL_THREAD_YIELD == 0x7f000900);
	TEST_CHECK(ZERO_EXPERIMENTAL_MEMORY_SLICE_SYSCALL_CREATE == 0x7f000400);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_CREATE == 0x7f000500);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SEND == 0x7f000501);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_RECEIVE == 0x7f000502);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_SHUTDOWN == 0x7f000503);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_SYSCALL_INSPECT == 0x7f000504);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_SYSCALL_SUBMIT == 0x7f000600);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_SYSCALL_RECEIVE == 0x7f000601);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_SYSCALL_REPLY == 0x7f000602);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_SYSCALL_COMPLETION_READ == 0x7f000603);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_SYSCALL_CANCEL == 0x7f000604);
	TEST_CHECK(SYSCALL_CLOCK_MONOTONIC == 0x7f000a00);
	TEST_CHECK(SYSCALL_ENOSYS == 38);
	TEST_CHECK(SYSCALL_ENOTSUP == 95);
	TEST_CHECK(SYSCALL_EAGAIN == 11);
	TEST_CHECK(SYSCALL_EMSGSIZE == 90);
	TEST_CHECK(SYSCALL_ECANCELED == 125);
	TEST_CHECK(KOBJECT_TYPE_MEMORY_OBJECT == 1);
	TEST_CHECK(KOBJECT_TYPE_PROCESS == 2);
	TEST_CHECK(KOBJECT_TYPE_THREAD == 3);
	TEST_CHECK(KOBJECT_TYPE_MEMORY_SLICE == 4);
	TEST_CHECK(KOBJECT_TYPE_ENDPOINT == 5);
	TEST_CHECK(KOBJECT_TYPE_WAIT_TOKEN == 6);
	TEST_CHECK(KOBJECT_TYPE_RESOURCE_DOMAIN == 7);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_DISCOVERY_CATALOG == 15);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_DISCOVERY_SCAN == 16);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_DISCOVERY_VIEW == 17);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_PROPOSAL == 18);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_RECEIPT == 19);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_CONTROL == 20);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_RESOURCE_BUNDLE == 21);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_PIO_RESOURCE == 22);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_MMIO_RESOURCE == 23);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_MMIO_MAPPING == 24);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_IRQ_RESOURCE == 25);
	TEST_CHECK(KOBJECT_TYPE_DEVICE_CLAIM_PIO_RESOURCE == 26);
	TEST_CHECK(KOBJECT_TYPE_WAITSET == 27);
	TEST_CHECK(KOBJECT_TYPE_CALL_COMPLETION == 28);
	TEST_CHECK(KOBJECT_TYPE_FIRMWARE_WINDOW == 29);
	TEST_CHECK(KOBJECT_TYPE_PCI_WINDOW == 30);
	TEST_CHECK(KOBJECT_TYPE_RESOURCE_GRANT == 31);
	TEST_CHECK(KOBJECT_TYPE_LAST == 31);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH == 1);
	TEST_CHECK(sizeof(zero_experimental_resource_grant_create_request_t) == 40);
	TEST_CHECK(sizeof(zero_experimental_resource_grant_description_t) == 48);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_DESCRIBE == 0x7f000120);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_CREATE == 0x7f000121);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_RELEASE == 0x7f000122);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_ROOT_OPEN == 0x7f000123);
	TEST_CHECK(ZERO_EXPERIMENTAL_RESOURCE_GRANT_SYSCALL_INSTALL == 0x7f000124);
	TEST_CHECK(ZERO_EXPERIMENTAL_PCI_WINDOW_ABI_EPOCH == 1);
	TEST_CHECK(sizeof(zero_experimental_pci_window_descriptor_t) == 32);
	TEST_CHECK(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_OPEN == 0x7f000d00);
	TEST_CHECK(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_DESCRIBE == 0x7f000d01);
	TEST_CHECK(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_MAP == 0x7f000d02);
	TEST_CHECK(ZERO_EXPERIMENTAL_PCI_WINDOW_SYSCALL_UNMAP == 0x7f000d03);
	TEST_CHECK(ZERO_EXPERIMENTAL_CALL_ABI_EPOCH == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_SUBMIT == ZERO_ABI_BIT(9));
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_CALL_RECEIVE == ZERO_ABI_BIT(10));
	TEST_CHECK(sizeof(zero_experimental_call_submit_descriptor_t) == 64);
	TEST_CHECK(sizeof(zero_experimental_call_receive_descriptor_t) == 64);
	TEST_CHECK(sizeof(zero_experimental_call_reply_descriptor_t) == 48);
	TEST_CHECK(sizeof(zero_experimental_call_completion_read_descriptor_t)
		== 64);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_SCAN == 0x7f000100);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_SCAN_NEXT == 0x7f000101);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_DESCRIBE == 0x7f000102);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_REVALIDATE == 0x7f000103);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_PROPOSE == 0x7f000104);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PROPOSAL_DESCRIBE == 0x7f000105);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_OPEN == 0x7f000106);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_READ == 0x7f000107);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_WAIT == 0x7f000108);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_FORGET == 0x7f000109);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_COMMIT == 0x7f00010a);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_MAP == 0x7f00010b);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_UNMAP == 0x7f00010c);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_OPEN == 0x7f00010d);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_STATE_READ == 0x7f00010e);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_REVOKE == 0x7f00010f);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_BUNDLE_DESCRIBE == 0x7f000110);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_READ == 0x7f000111);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_WRITE == 0x7f000112);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ARM == 0x7f000113);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_WAIT == 0x7f000114);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_DELIVERY_READ == 0x7f000115);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ACK == 0x7f000116);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_MASK == 0x7f000117);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PUBLISH == 0x7f000118);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_ABI_EPOCH == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_TOKEN_CREATE == 0x7f000300);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_CANCEL == 0x7f000301);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAIT == 0x7f000302);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_FUTEX_WAKE == 0x7f000303);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_PROCESS_WAIT == 0x7f000304);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_CREATE == 0x7f000305);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_ADD == 0x7f000306);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_DELETE == 0x7f000307);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_SYSCALL_WAITSET_WAIT == 0x7f000308);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE == 16);
	TEST_CHECK(sizeof(zero_experimental_device_scan_next_descriptor_t) == 16);
	TEST_CHECK(offsetof(zero_experimental_device_scan_next_descriptor_t,
		view_handle) == 8);
	TEST_CHECK(ZERO_EXPERIMENTAL_DEVICE_DISCOVERY_RECORD_SPAN_MAX == 96);
	TEST_CHECK(sizeof(zero_experimental_device_profile_header_record_t) == 64);
	TEST_CHECK(sizeof(zero_experimental_device_profile_resource_request_record_t)
		== 80);
	TEST_CHECK(sizeof(zero_experimental_device_proposal_summary_record_t) == 128);
	TEST_CHECK(sizeof(zero_experimental_device_proposal_resource_record_t) == 104);
	TEST_CHECK(sizeof(zero_experimental_device_receipt_status_record_t) == 128);
	TEST_CHECK(SYSCALL_ENODEV == 19);
	TEST_CHECK(SYSCALL_EINPROGRESS == 115);
	TEST_CHECK(ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE
		== BIT(7));
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SEND == BIT(32));
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_RECEIVE == BIT(33));
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_SHUTDOWN == BIT(34));
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_RIGHT_INSPECT == BIT(35));
	TEST_CHECK(CAP_RIGHT_WAIT_BIND == BIT(36));
	TEST_CHECK(CAP_RIGHT_WAIT_CANCEL == BIT(37));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT == BIT(38));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_CHILD
		== BIT(39));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_PROCESS
		== BIT(40));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_ENDPOINT
		== BIT(41));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME
		== BIT(42));
	TEST_CHECK(ZERO_EXPERIMENTAL_CONSTRUCTION_RESOURCE_DOMAIN_RIGHT_CREATE_WAITSET
		== BIT(18));
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_CONTROL == BIT(7));
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_WAITSET_RIGHT_WAIT == BIT(8));
	TEST_CHECK((ZERO_EXPERIMENTAL_MEMORY_SLICE_RIGHT_MASK
		& CAP_RIGHT_MEMORY_SEAL) == 0);
	TEST_CHECK((ZERO_EXPERIMENTAL_MEMORY_SLICE_RIGHT_MASK
		& ZERO_EXPERIMENTAL_MEMORY_SLICE_MEMORY_RIGHT_CREATE_SLICE) == 0);
	TEST_CHECK(sizeof(zero_experimental_construction_process_inspect_descriptor_t)
		== 64);
	TEST_CHECK(alignof(
		zero_experimental_construction_process_inspect_descriptor_t) == 8);
	TEST_CHECK(offsetof(
		zero_experimental_construction_process_inspect_descriptor_t,
		state) == 16);
	TEST_CHECK(offsetof(
		zero_experimental_construction_process_inspect_descriptor_t,
		process_identity) == 24);
	TEST_CHECK(offsetof(
		zero_experimental_construction_process_inspect_descriptor_t,
		audit_cookie) == 32);
	TEST_CHECK(offsetof(
		zero_experimental_construction_process_inspect_descriptor_t,
		reserved2) == 40);

	TEST_CHECK(sizeof(zero_experimental_memory_slice_create_descriptor_t) == 56);
	TEST_CHECK(offsetof(zero_experimental_memory_slice_create_descriptor_t,
		parent_memory) == 16);
	TEST_CHECK(offsetof(zero_experimental_memory_slice_create_descriptor_t,
		rights) == 48);
	TEST_CHECK(sizeof(zero_experimental_endpoint_create_descriptor_t) == 80);
	TEST_CHECK(ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH == 1);
	TEST_CHECK(offsetof(zero_experimental_endpoint_create_descriptor_t,
		queue_depth) == 16);
	TEST_CHECK(offsetof(zero_experimental_endpoint_create_descriptor_t,
		rights) == 48);
	TEST_CHECK(sizeof(zero_experimental_endpoint_send_descriptor_t) == 80);
	TEST_CHECK(offsetof(zero_experimental_endpoint_send_descriptor_t,
		deadline_ns) == 16);
	TEST_CHECK(offsetof(zero_experimental_endpoint_send_descriptor_t,
		attachments_offset) == 64);
	TEST_CHECK(sizeof(zero_experimental_endpoint_attachment_t) == 32);
	TEST_CHECK(offsetof(zero_experimental_endpoint_attachment_t, operation)
		== 20);
	TEST_CHECK(sizeof(zero_experimental_endpoint_receive_descriptor_t) == 88);
	TEST_CHECK(offsetof(zero_experimental_endpoint_receive_descriptor_t,
		inline_capacity) == 32);
	TEST_CHECK(offsetof(zero_experimental_endpoint_receive_descriptor_t,
		transaction_tag) == 48);
	TEST_CHECK(offsetof(zero_experimental_endpoint_receive_descriptor_t,
		required_size) == 80);
	TEST_CHECK(sizeof(zero_experimental_endpoint_attachment_result_t) == 24);
	TEST_CHECK(offsetof(zero_experimental_endpoint_attachment_result_t,
		object_type) == 16);
	TEST_CHECK(sizeof(zero_experimental_endpoint_inspect_descriptor_t) == 64);
	TEST_CHECK(offsetof(zero_experimental_endpoint_inspect_descriptor_t,
		lifecycle) == 16);
	TEST_CHECK(offsetof(zero_experimental_endpoint_inspect_descriptor_t,
		state_sequence) == 56);
	TEST_CHECK(ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAGIC == 0x5854535a);
	TEST_CHECK(ZERO_EXPERIMENTAL_SERIAL_TX_V1_VERSION == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_SERIAL_TX_V1_OPCODE == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_SERIAL_TX_V1_MAX_PAYLOAD == 16);
	TEST_CHECK(sizeof(zero_experimental_serial_tx_v1_header_t) == 16);
	TEST_CHECK(offsetof(zero_experimental_serial_tx_v1_header_t, magic) == 0);
	TEST_CHECK(offsetof(zero_experimental_serial_tx_v1_header_t, version) == 4);
	TEST_CHECK(offsetof(zero_experimental_serial_tx_v1_header_t, flags) == 6);
	TEST_CHECK(offsetof(zero_experimental_serial_tx_v1_header_t,
		payload_length) == 8);
	TEST_CHECK(offsetof(zero_experimental_serial_tx_v1_header_t, reserved) == 12);
	TEST_CHECK(sizeof(zero_experimental_wait_token_create_descriptor_t) == 32);
	TEST_CHECK(offsetof(zero_experimental_wait_token_create_descriptor_t,
		rights) == 16);
	TEST_CHECK(sizeof(zero_experimental_wait_waitset_create_descriptor_t) == 48);
	TEST_CHECK(offsetof(zero_experimental_wait_waitset_create_descriptor_t,
		quota_domain) == 40);
	TEST_CHECK(sizeof(zero_experimental_wait_waitset_add_descriptor_t) == 64);
	TEST_CHECK(offsetof(zero_experimental_wait_waitset_add_descriptor_t,
		source_kind) == 32);
	TEST_CHECK(sizeof(zero_experimental_wait_waitset_record_t) == 16);
	TEST_CHECK(sizeof(zero_experimental_wait_waitset_wait_descriptor_t) == 64);
	TEST_CHECK(offsetof(zero_experimental_wait_waitset_wait_descriptor_t,
		records_address) == 32);
	TEST_CHECK(sizeof(
		zero_experimental_construction_quota_domain_create_descriptor_t)
		== 136);
	TEST_CHECK(offsetof(
		zero_experimental_construction_quota_domain_create_descriptor_t,
		parent_domain) == 16);
	TEST_CHECK(offsetof(
		zero_experimental_construction_quota_domain_create_descriptor_t,
		rights) == 104);
	TEST_CHECK(sizeof(zero_experimental_construction_process_create_descriptor_t)
		== 64);
	TEST_CHECK(offsetof(
		zero_experimental_construction_process_create_descriptor_t,
		quota_domain) == 16);
	TEST_CHECK(sizeof(zero_experimental_wait_process_exit_record_t) == 80);
	TEST_CHECK(alignof(zero_experimental_wait_process_exit_record_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		reason) == 6);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		status) == 16);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		process_identity) == 24);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		timestamp_ns) == 40);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		fault_address) == 48);
	TEST_CHECK(offsetof(zero_experimental_wait_process_exit_record_t,
		audit_cookie) == 64);
	TEST_CHECK(sizeof(zero_experimental_wait_process_wait_descriptor_t) == 112);
	TEST_CHECK(alignof(zero_experimental_wait_process_wait_descriptor_t) == 8);
	TEST_CHECK(offsetof(zero_experimental_wait_process_wait_descriptor_t,
		deadline_ns) == 16);
	TEST_CHECK(offsetof(zero_experimental_wait_process_wait_descriptor_t,
		wait_token) == 24);
	TEST_CHECK(offsetof(zero_experimental_wait_process_wait_descriptor_t,
		exit_record) == 32);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_NORMAL == 1);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_TERMINATED == 2);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_USER_FAULT == 3);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_LAST_THREAD == 4);
	TEST_CHECK(ZERO_EXPERIMENTAL_WAIT_PROCESS_EXIT_REASON_CONSTRUCTION == 5);
	return true;
}
