#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>

#define ZERO_EXPERIMENTAL_DEVICE_ABI_EPOCH 2U

#define ZERO_EXPERIMENTAL_DEVICE_RECORD_HEADER_SIZE 8U
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_REQUEST_SIZE 64U
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_SIZE 64U
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_REQUEST_SIZE 48U
#define ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE 16U
#define ZERO_EXPERIMENTAL_DEVICE_DISCOVERY_RECORD_SPAN_MAX 96U

#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_SCAN UINT64_C(0x7f000100)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_SCAN_NEXT UINT64_C(0x7f000101)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_DESCRIBE UINT64_C(0x7f000102)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_VIEW_REVALIDATE UINT64_C(0x7f000103)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_PROPOSE UINT64_C(0x7f000104)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PROPOSAL_DESCRIBE UINT64_C(0x7f000105)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_OPEN UINT64_C(0x7f000106)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_READ UINT64_C(0x7f000107)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_STATE_WAIT UINT64_C(0x7f000108)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_RECEIPT_FORGET UINT64_C(0x7f000109)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CLAIM_COMMIT UINT64_C(0x7f00010a)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_MAP UINT64_C(0x7f00010b)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_MMIO_UNMAP UINT64_C(0x7f00010c)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CATALOG_OPEN UINT64_C(0x7f00010d)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_STATE_READ UINT64_C(0x7f00010e)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_CONTROL_REVOKE UINT64_C(0x7f00010f)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_BUNDLE_DESCRIBE UINT64_C(0x7f000110)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_READ UINT64_C(0x7f000111)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PIO_WRITE UINT64_C(0x7f000112)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ARM UINT64_C(0x7f000113)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_WAIT UINT64_C(0x7f000114)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_DELIVERY_READ UINT64_C(0x7f000115)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_ACK UINT64_C(0x7f000116)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_IRQ_MASK UINT64_C(0x7f000117)
#define ZERO_EXPERIMENTAL_DEVICE_SYSCALL_PUBLISH UINT64_C(0x7f000118)

#define ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_PROPERTIES 8U
#define ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_RESOURCES 8U
#define ZERO_EXPERIMENTAL_DEVICE_PUBLISH_REQUEST_SIZE 920U

#define ZERO_EXPERIMENTAL_DEVICE_SCAN_END 0
#define ZERO_EXPERIMENTAL_DEVICE_SCAN_ITEM 1

#define ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ (UINT32_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE (UINT32_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_READ \
		| ZERO_EXPERIMENTAL_DEVICE_MMIO_PROT_WRITE)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_FIXED_NOREPLACE \
	(UINT32_C(1) << 0)

#define ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_LEVEL_SERVICE_REQUIRED \
	(UINT32_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_EDGE_OBSERVED \
	(UINT32_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_OVERFLOW \
	(UINT32_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_NONBLOCK \
	(UINT16_C(1) << 0)

#define ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL (UINT16_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL (UINT16_C(1) << 1)

#define ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_PROPERTY UINT16_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE UINT16_C(3)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL UINT16_C(4)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL UINT16_C(5)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL UINT16_C(6)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DELIVERY UINT16_C(7)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER UINT16_C(8)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST UINT16_C(9)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY UINT16_C(10)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_GROUP_MEMBER UINT16_C(11)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_RESOURCE UINT16_C(12)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_PIO_DETAIL UINT16_C(13)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_MMIO_DETAIL UINT16_C(14)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_IRQ_DETAIL UINT16_C(15)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_RISK UINT16_C(16)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_INSTALL UINT16_C(17)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_RECEIPT_STATUS UINT16_C(18)
#define ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_LOCATOR UINT16_C(19)

#define ZERO_EXPERIMENTAL_DEVICE_LOCATOR_KIND_PCI_FUNCTION UINT16_C(1)
/* 2 曾用于 LEGACY_IO（用端口范围当设备身份），已退役，不复用。 */
#define ZERO_EXPERIMENTAL_DEVICE_LOCATOR_KIND_FIRMWARE_DEVICE UINT16_C(3)

/*
 * 固件身份：_HID 打包成 8 字节 ASCII（大端，首字节最高位），_UID 是固件给的
 * 实例号。端口、MMIO、IRQ 全部只出现在 resources 里，不参与身份。
 *
 * UID_DECLARED 区分"固件写了 _UID 0"与"没写 _UID"：ACPI 里两者取值相同，
 * 但排障时必须能分辨。
 */
#define ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_FLAG_UID_DECLARED UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_HID(a, b, c, d, e, f, g, h) \
	(((uint64_t)(uint8_t)(a) << 56) | ((uint64_t)(uint8_t)(b) << 48) \
	 | ((uint64_t)(uint8_t)(c) << 40) | ((uint64_t)(uint8_t)(d) << 32) \
	 | ((uint64_t)(uint8_t)(e) << 24) | ((uint64_t)(uint8_t)(f) << 16) \
	 | ((uint64_t)(uint8_t)(g) << 8) | (uint64_t)(uint8_t)(h))

#define ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_KERNEL_VERIFIED UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_PROVIDER_ATTESTED UINT16_C(2)

#define ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_OPTIONAL UINT16_C(2)

#define ZERO_EXPERIMENTAL_DEVICE_EXPANSION_REQUESTED (UINT32_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_EXPANSION_ISOLATION (UINT32_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_EXPANSION_RESET (UINT32_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_EXPANSION_SHARED_RESOURCE (UINT32_C(1) << 3)

#define ZERO_EXPERIMENTAL_DEVICE_RISK_GROUP_EXPANDED UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_RISK_TRUSTED_UNISOLATED UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_RISK_SHARED_RESET UINT32_C(3)
#define ZERO_EXPERIMENTAL_DEVICE_RISK_SHARED_RESOURCE UINT32_C(4)

#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_MANAGER UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER UINT16_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_RECEIPT UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_CLAIM_CONTROL UINT16_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_RESOURCE_BUNDLE UINT16_C(3)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_PIO UINT16_C(4)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_MMIO UINT16_C(5)
#define ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_IRQ UINT16_C(6)

#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_PREPARED UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTING UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_COMMITTED UINT32_C(3)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_ABORTED UINT32_C(4)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_REVOKING UINT32_C(5)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_RELEASED UINT32_C(6)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_QUARANTINED UINT32_C(7)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_TERMINAL_REMOVED UINT32_C(8)
#define ZERO_EXPERIMENTAL_DEVICE_STATE_WAIT_NONBLOCK (UINT32_C(1) << 0)

#define ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO UINT16_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO UINT16_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ UINT16_C(3)

#define ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT (UINT32_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE (UINT32_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_FLAG_TRUSTED_UNISOLATED (UINT32_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_FLAG_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT \
		| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE \
		| ZERO_EXPERIMENTAL_DEVICE_FLAG_TRUSTED_UNISOLATED)

#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PLATFORM UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_NAMESPACE_PCI UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PLATFORM_INSTANCE UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_VENDOR_ID UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_DEVICE_ID UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_CLASS UINT32_C(3)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_SUBCLASS UINT32_C(4)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_PCI_PROG_IF UINT32_C(5)
#define ZERO_EXPERIMENTAL_DEVICE_PROPERTY_VALUE_U32 UINT32_C(1)

#define ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_COM2 UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_PLATFORM_INSTANCE_PS2_KEYBOARD UINT32_C(3)

/* Canonical epoch-1 class identities, encoded as identity low/high words. */
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_LOW \
	UINT64_C(0x315452415547454c)
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_UART_16550_HIGH \
	UINT64_C(0x454c42495441504d)
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_PS2_KEYBOARD_LOW \
	UINT64_C(0x3253504b5944424b)
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_LEGACY_PS2_KEYBOARD_HIGH \
	UINT64_C(0x4452414f42444e41)
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_LOW \
	UINT64_C(0x4147565348434f42)
#define ZERO_EXPERIMENTAL_DEVICE_CLASS_QEMU_BOCHS_VGA_HIGH \
	UINT64_C(0x3144455453455451)

#define ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_READ (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_WRITE (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_READ \
		| ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_WRITE)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_MMIO_MAPPING_RIGHT_UNMAP | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ARM (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_WAIT (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_READ_DELIVERY (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ACK (UINT64_C(1) << 3)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK_OPERATION (UINT64_C(1) << 4)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ARM \
		| ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_WAIT \
		| ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_READ_DELIVERY \
		| ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_ACK \
		| ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK_OPERATION)

#define ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_8 (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_16 (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_32 (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_8 \
		| ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_16 \
		| ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_32)
#define ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC UINT64_C(1)
/*
 * IRQ 服务策略：level 设备要求"服务到电平撤销"，edge 设备没有电平可读，
 * 只能按边沿计数投递。两者是不同语义，不是同一策略的强弱档。
 */
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE UINT64_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_EDGE_COUNT UINT64_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_ROUTE_GSI UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_LEVEL UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_TRIGGER_EDGE UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_HIGH UINT32_C(1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_POLARITY_LOW UINT32_C(2)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM (UINT32_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_KEEP_MASKED (UINT32_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM \
		| ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_KEEP_MASKED)

/* Rights are object-local; bit positions may be reused by different types. */
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_DESCRIBE_HARDWARE \
	(UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PROPOSE (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_RECEIPT_OPEN \
	(UINT64_C(1) << 3)
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PUBLISH (UINT64_C(1) << 4)
#define ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_SCAN \
		| ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_DESCRIBE_HARDWARE \
		| ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PROPOSE \
		| ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_RECEIPT_OPEN \
		| ZERO_EXPERIMENTAL_DEVICE_CATALOG_RIGHT_PUBLISH \
		| CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_NEXT (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_SCAN_RIGHT_NEXT | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_DESCRIBE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_PROPOSE (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_DESCRIBE \
		| ZERO_EXPERIMENTAL_DEVICE_VIEW_RIGHT_PROPOSE | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_DESCRIBE \
		| ZERO_EXPERIMENTAL_DEVICE_PROPOSAL_RIGHT_COMMIT | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_WAIT_STATE (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_FORGET (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_READ_STATE \
		| ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_WAIT_STATE \
		| ZERO_EXPERIMENTAL_DEVICE_RECEIPT_RIGHT_FORGET | CAP_RIGHT_CLOSE)
#define ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_READ_STATE (UINT64_C(1) << 0)
#define ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE (UINT64_C(1) << 1)
#define ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_WAIT_STATE (UINT64_C(1) << 2)
#define ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE (UINT64_C(1) << 0)

typedef struct zero_experimental_device_identity {
	uint64_t low;
	uint64_t high;
} zero_experimental_device_identity_t;

typedef struct zero_experimental_device_record_header {
	uint16_t type;
	uint16_t flags;
	uint32_t size;
} zero_experimental_device_record_header_t;

typedef struct zero_experimental_device_publish_property {
	uint32_t namespace_id;
	uint32_t key;
	uint32_t value;
	uint32_t reserved;
} zero_experimental_device_publish_property_t;

/* Tagged resource: detail fields are interpreted by `type`, no union. */
typedef struct zero_experimental_device_publish_resource {
	uint64_t key;
	uint64_t length;
	uint64_t operation_rights;
	uint64_t minimum_granularity;
	uint64_t policy0;
	uint64_t policy1;
	uint16_t type;
	uint16_t flags;
	uint32_t policy_flags;
	uint64_t detail0;
	uint64_t detail1;
	uint64_t detail2;
	uint32_t detail3;
	uint32_t detail4;
} zero_experimental_device_publish_resource_t;

typedef struct zero_experimental_device_publish_locator {
	uint16_t kind;
	uint16_t reserved0;
	uint32_t reserved1;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint8_t pci_reserved;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t class_code;
	uint8_t subclass;
	uint8_t prog_if;
	uint16_t reserved2;
	/* 固件身份字段，含义同 zero_experimental_device_locator_record_t。 */
	uint64_t firmware_hid;
	uint32_t firmware_uid;
	uint32_t firmware_flags;
	uint64_t reserved3;
} zero_experimental_device_publish_locator_t;

typedef struct zero_experimental_device_publish_request {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t expected_generation;
	uint16_t property_count;
	uint16_t resource_count;
	uint32_t reserved0;
	zero_experimental_device_identity_t class_identity;
	zero_experimental_device_publish_locator_t locator;
	zero_experimental_device_publish_property_t
		properties[ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_PROPERTIES];
	zero_experimental_device_publish_resource_t
		resources[ZERO_EXPERIMENTAL_DEVICE_PUBLISH_MAX_RESOURCES];
} zero_experimental_device_publish_request_t;

typedef struct zero_experimental_device_scan_next_descriptor {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t view_handle;
} zero_experimental_device_scan_next_descriptor_t;

typedef struct zero_experimental_device_profile_header_record {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t request_identity;
	uint32_t profile_flags;
	uint16_t resource_request_count;
	uint16_t reserved0;
	uint64_t manager_control_install_tag;
	uint64_t target_bundle_install_tag;
	uint64_t reserved1[2];
} zero_experimental_device_profile_header_record_t;

typedef struct zero_experimental_device_profile_resource_request_record {
	zero_experimental_device_record_header_t header;
	uint64_t view_resource_key;
	uint16_t expected_resource_type;
	uint16_t requirement;
	uint32_t request_flags;
	uint64_t requested_operation_rights;
	uint64_t requested_offset;
	uint64_t requested_length;
	uint64_t type_request_word0;
	uint64_t type_request_word1;
	uint64_t output_install_tag;
	uint64_t reserved;
} zero_experimental_device_profile_resource_request_record_t;

typedef struct zero_experimental_device_proposal_summary_record {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t request_identity;
	zero_experimental_device_identity_t proposal_identity;
	zero_experimental_device_identity_t manifest_identity;
	uint64_t receipt_handle;
	uint64_t reserved0[2];
	uint64_t target_process_identity;
	uint64_t expiry_ns;
	uint64_t topology_generation;
	uint32_t proposal_flags;
	uint16_t group_member_count;
	uint16_t resource_count;
	uint16_t output_install_count;
	uint16_t risk_record_count;
	uint32_t total_record_count;
	uint64_t reserved1;
} zero_experimental_device_proposal_summary_record_t;

typedef struct zero_experimental_device_proposal_group_member_record {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t device_identity;
	uint64_t device_generation;
	uint32_t expansion_reason_mask;
	uint32_t member_flags;
	uint64_t group_generation;
	uint64_t reserved;
} zero_experimental_device_proposal_group_member_record_t;

typedef struct zero_experimental_device_proposal_resource_record {
	zero_experimental_device_record_header_t header;
	uint64_t resource_key;
	zero_experimental_device_identity_t owning_identity;
	uint64_t owning_generation;
	uint64_t resource_epoch;
	uint16_t resource_type;
	uint16_t requirement;
	uint32_t granted_flags;
	uint64_t granted_operation_rights;
	uint64_t granted_offset;
	uint64_t granted_length;
	uint64_t granted_policy_word0;
	uint64_t granted_policy_word1;
	uint64_t reserved;
} zero_experimental_device_proposal_resource_record_t;

typedef struct zero_experimental_device_proposal_risk_record {
	zero_experimental_device_record_header_t header;
	uint32_t risk_kind;
	uint32_t risk_flags;
	zero_experimental_device_identity_t affected_identity;
	uint64_t detail_word;
} zero_experimental_device_proposal_risk_record_t;

typedef struct zero_experimental_device_proposal_install_record {
	zero_experimental_device_record_header_t header;
	uint64_t install_tag;
	uint64_t future_handle;
	uint64_t resource_key;
	uint16_t target_table;
	uint16_t object_kind;
	uint32_t install_flags;
	uint64_t operation_rights;
	uint64_t reserved;
} zero_experimental_device_proposal_install_record_t;

typedef struct zero_experimental_device_receipt_status_record {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t request_identity;
	zero_experimental_device_identity_t proposal_identity;
	zero_experimental_device_identity_t manifest_identity;
	zero_experimental_device_identity_t claim_identity;
	uint64_t prepared_proposal_handle;
	uint64_t state_sequence;
	uint32_t state;
	uint32_t state_flags;
	uint32_t commit_errno;
	uint32_t cleanup_errno;
	uint32_t revoke_reason;
	uint32_t reserved;
	uint64_t committed_timestamp_ns;
	uint64_t terminal_timestamp_ns;
} zero_experimental_device_receipt_status_record_t;

typedef struct zero_experimental_device_summary_record {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t identity;
	uint64_t generation;
	uint64_t topology_generation;
	zero_experimental_device_identity_t class_identity;
	uint32_t flags;
	uint16_t resource_count;
	uint16_t property_count;
	uint64_t reserved;
} zero_experimental_device_summary_record_t;

typedef struct zero_experimental_device_locator_record {
	zero_experimental_device_record_header_t header;
	uint16_t kind;
	uint16_t evidence;
	uint32_t reserved;
	uint16_t segment;
	uint8_t bus;
	uint8_t device;
	uint8_t function;
	uint8_t pci_reserved;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t class_code;
	uint8_t subclass;
	uint8_t prog_if;
	uint16_t reserved2;
	uint64_t firmware_hid;
	uint32_t firmware_uid;
	uint32_t firmware_flags;
} zero_experimental_device_locator_record_t;

typedef struct zero_experimental_device_property_u32_record {
	zero_experimental_device_record_header_t header;
	uint32_t namespace_id;
	uint32_t key;
	uint32_t value_type;
	uint32_t value_length;
	uint64_t reserved;
	uint32_t value;
	uint32_t stream_padding;
} zero_experimental_device_property_u32_record_t;

typedef struct zero_experimental_device_view_resource_record {
	zero_experimental_device_record_header_t header;
	uint64_t resource_key;
	uint16_t resource_type;
	uint16_t resource_flags;
	uint32_t policy_flags;
	uint64_t operation_rights;
	uint64_t logical_length;
	uint64_t minimum_granularity;
	uint64_t policy0;
	uint64_t policy1;
	zero_experimental_device_identity_t owning_identity;
	uint64_t owning_generation;
	uint64_t resource_epoch;
} zero_experimental_device_view_resource_record_t;

typedef struct zero_experimental_device_pio_detail_record {
	zero_experimental_device_record_header_t header;
	uint64_t resource_key;
	uint64_t base;
	uint64_t length;
	uint32_t width_mask;
	uint32_t reserved;
} zero_experimental_device_pio_detail_record_t;

typedef struct zero_experimental_device_mmio_detail_record {
	zero_experimental_device_record_header_t header;
	uint64_t resource_key;
	uint64_t physical_base;
	uint64_t length;
	uint64_t page_granularity;
	uint32_t cache_policy;
	uint32_t reserved;
} zero_experimental_device_mmio_detail_record_t;

typedef struct zero_experimental_device_irq_detail_record {
	zero_experimental_device_record_header_t header;
	uint64_t resource_key;
	uint32_t route_kind;
	uint32_t source;
	uint32_t trigger;
	uint32_t polarity;
	uint64_t reserved;
} zero_experimental_device_irq_detail_record_t;

typedef struct zero_experimental_device_mmio_map_request {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t resource_offset;
	uint64_t length;
	uint64_t target_virtual_address;
	zero_experimental_device_identity_t request_identity;
	uint32_t protections;
	uint32_t mapping_flags;
	uint64_t reserved;
} zero_experimental_device_mmio_map_request_t;

typedef struct zero_experimental_device_irq_delivery {
	zero_experimental_device_record_header_t header;
	zero_experimental_device_identity_t delivery_identity;
	uint64_t resource_epoch;
	uint64_t delivery_sequence;
	uint32_t delivery_flags;
	uint32_t coalesced_count;
	uint64_t timestamp_ns;
	uint64_t reserved;
} zero_experimental_device_irq_delivery_t;

typedef struct zero_experimental_device_irq_wait_request {
	uint32_t size;
	uint16_t epoch;
	uint16_t flags;
	uint64_t deadline_ns;
	uint64_t wait_token;
	uint64_t reserved0;
	uint64_t reserved1[2];
} zero_experimental_device_irq_wait_request_t;

static_assert(sizeof(zero_experimental_device_identity_t) == 16);
static_assert(alignof(zero_experimental_device_identity_t) == 8);
static_assert(sizeof(zero_experimental_device_record_header_t)
	== ZERO_EXPERIMENTAL_DEVICE_RECORD_HEADER_SIZE);
static_assert(offsetof(zero_experimental_device_record_header_t, type) == 0);
static_assert(offsetof(zero_experimental_device_record_header_t, flags) == 2);
static_assert(offsetof(zero_experimental_device_record_header_t, size) == 4);
static_assert(sizeof(zero_experimental_device_scan_next_descriptor_t)
	== ZERO_EXPERIMENTAL_DEVICE_SCAN_NEXT_DESCRIPTOR_SIZE);
static_assert(alignof(zero_experimental_device_scan_next_descriptor_t) == 8);
static_assert(offsetof(zero_experimental_device_scan_next_descriptor_t,
	view_handle) == 8);
static_assert(sizeof(zero_experimental_device_profile_header_record_t) == 64);
static_assert(sizeof(zero_experimental_device_profile_resource_request_record_t)
	== 80);
static_assert(sizeof(zero_experimental_device_proposal_summary_record_t) == 128);
static_assert(sizeof(zero_experimental_device_proposal_group_member_record_t)
	== 56);
static_assert(sizeof(zero_experimental_device_proposal_resource_record_t) == 104);
static_assert(sizeof(zero_experimental_device_proposal_risk_record_t) == 40);
static_assert(sizeof(zero_experimental_device_proposal_install_record_t) == 56);
static_assert(sizeof(zero_experimental_device_receipt_status_record_t) == 128);
static_assert(offsetof(zero_experimental_device_proposal_summary_record_t,
	target_process_identity) == 80);
static_assert(offsetof(zero_experimental_device_proposal_resource_record_t,
	resource_type) == 48);
static_assert(offsetof(zero_experimental_device_receipt_status_record_t,
	state) == 88);
static_assert(sizeof(zero_experimental_device_summary_record_t) == 72);
static_assert(sizeof(zero_experimental_device_locator_record_t) == 48);
static_assert(offsetof(zero_experimental_device_locator_record_t, firmware_hid) == 32);
static_assert(offsetof(zero_experimental_device_locator_record_t, firmware_uid) == 40);
static_assert(offsetof(zero_experimental_device_locator_record_t, firmware_flags) == 44);
static_assert(sizeof(zero_experimental_device_property_u32_record_t) == 40);
static_assert(offsetof(zero_experimental_device_property_u32_record_t, value)
	== 32);
static_assert(offsetof(zero_experimental_device_property_u32_record_t,
	stream_padding) == 36);
static_assert(sizeof(zero_experimental_device_view_resource_record_t) == 96);
static_assert(sizeof(zero_experimental_device_pio_detail_record_t) == 40);
static_assert(sizeof(zero_experimental_device_mmio_detail_record_t) == 48);
static_assert(sizeof(zero_experimental_device_irq_detail_record_t) == 40);

static_assert(sizeof(zero_experimental_device_mmio_map_request_t)
	== ZERO_EXPERIMENTAL_DEVICE_MMIO_MAP_REQUEST_SIZE);
static_assert(alignof(zero_experimental_device_mmio_map_request_t) == 8);
static_assert(offsetof(zero_experimental_device_mmio_map_request_t, epoch) == 4);
static_assert(offsetof(zero_experimental_device_mmio_map_request_t,
	resource_offset) == 8);
static_assert(offsetof(zero_experimental_device_mmio_map_request_t,
	request_identity) == 32);
static_assert(offsetof(zero_experimental_device_mmio_map_request_t,
	protections) == 48);
static_assert(offsetof(zero_experimental_device_mmio_map_request_t,
	reserved) == 56);

static_assert(sizeof(zero_experimental_device_irq_delivery_t)
	== ZERO_EXPERIMENTAL_DEVICE_IRQ_DELIVERY_SIZE);
static_assert(alignof(zero_experimental_device_irq_delivery_t) == 8);
static_assert(offsetof(zero_experimental_device_irq_delivery_t,
	delivery_identity) == 8);
static_assert(offsetof(zero_experimental_device_irq_delivery_t,
	resource_epoch) == 24);
static_assert(offsetof(zero_experimental_device_irq_delivery_t,
	delivery_sequence) == 32);
static_assert(offsetof(zero_experimental_device_irq_delivery_t,
	timestamp_ns) == 48);
static_assert(offsetof(zero_experimental_device_irq_delivery_t, reserved) == 56);

static_assert(sizeof(zero_experimental_device_irq_wait_request_t)
	== ZERO_EXPERIMENTAL_DEVICE_IRQ_WAIT_REQUEST_SIZE);
static_assert(alignof(zero_experimental_device_irq_wait_request_t) == 8);
static_assert(offsetof(zero_experimental_device_irq_wait_request_t, epoch) == 4);
static_assert(offsetof(zero_experimental_device_irq_wait_request_t,
	deadline_ns) == 8);
static_assert(offsetof(zero_experimental_device_irq_wait_request_t,
	wait_token) == 16);
static_assert(offsetof(zero_experimental_device_irq_wait_request_t,
	reserved0) == 24);
static_assert(offsetof(zero_experimental_device_irq_wait_request_t,
	reserved1) == 32);

static_assert(sizeof(zero_experimental_device_publish_property_t) == 16);
static_assert(sizeof(zero_experimental_device_publish_resource_t) == 88);
static_assert(sizeof(zero_experimental_device_publish_locator_t) == 48);
static_assert(sizeof(zero_experimental_device_publish_request_t)
	== ZERO_EXPERIMENTAL_DEVICE_PUBLISH_REQUEST_SIZE);
static_assert(alignof(zero_experimental_device_publish_request_t) == 8);
static_assert(offsetof(zero_experimental_device_publish_request_t, epoch) == 4);
static_assert(offsetof(zero_experimental_device_publish_request_t,
	expected_generation) == 8);
static_assert(offsetof(zero_experimental_device_publish_request_t,
	class_identity) == 24);
static_assert(offsetof(zero_experimental_device_publish_request_t, locator) == 40);
static_assert(offsetof(zero_experimental_device_publish_request_t, properties) == 88);
static_assert(offsetof(zero_experimental_device_publish_request_t, resources) == 216);
