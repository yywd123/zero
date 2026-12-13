#pragma once

#include <stddef.h>
#include <stdint.h>

#include <zero/abi.h>
#include <zero/experimental/memory_object.h>

#define ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_EPOCH 4U

#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_CREATE \
	UINT64_C(0x7f000200)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_TERMINATE \
	UINT64_C(0x7f000201)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_PROCESS_INSPECT \
	UINT64_C(0x7f000202)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_CREATE \
	UINT64_C(0x7f000203)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_START \
	UINT64_C(0x7f000204)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_SUSPEND \
	UINT64_C(0x7f000205)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_RESUME \
	UINT64_C(0x7f000206)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_TERMINATE \
	UINT64_C(0x7f000207)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_THREAD_INSPECT \
	UINT64_C(0x7f000208)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_QUOTA_DOMAIN_CREATE \
	UINT64_C(0x7f000209)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_SYSCALL_MEMORY_MAP_INTO_PROCESS \
	UINT64_C(0x7f00020a)

/* Rights are object-local; bit positions are intentionally reusable. */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD \
	(UINT64_C(1) << 16)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY \
	(UINT64_C(1) << 17)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE \
	(UINT64_C(1) << 19)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT \
	(UINT64_C(1) << 20)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY \
	(UINT64_C(1) << 21)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT \
	(UINT64_C(1) << 38)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME \
	(UINT64_C(1) << 42)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_CREATE_THREAD \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_MAP_MEMORY \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_TERMINATE \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSPECT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_WAIT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_BIND_LIFETIME \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START (UINT64_C(1) << 24)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND (UINT64_C(1) << 25)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE \
	(UINT64_C(1) << 26)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT (UINT64_C(1) << 27)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_START \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_SUSPEND \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_TERMINATE \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_RIGHT_INSPECT \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_CHILD \
	(UINT64_C(1) << 39)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_PROCESS \
	(UINT64_C(1) << 40)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_ENDPOINT \
	(UINT64_C(1) << 41)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_WAITSET \
	(UINT64_C(1) << 18)
#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_MASK \
	(ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_CHILD \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_PROCESS \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_ENDPOINT \
		| ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_RIGHT_CREATE_WAITSET \
		| CAP_RIGHT_DUPLICATE | CAP_RIGHT_TRANSFER | CAP_RIGHT_CLOSE \
		| CAP_RIGHT_REVOKE)

#define ZERO_EXPERIMENTAL_CONSTRUCTION_ABI_IDENTITY_ZERO_NATIVE UINT64_C(1)

enum zero_experimental_construction_process_state {
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_INERT = 1,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_ACTIVE = 2,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_TERMINATING = 3,
	ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_STATE_EXITED = 4,
};

enum zero_experimental_construction_thread_state {
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_INERT = 1,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNABLE = 2,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_RUNNING = 3,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_BLOCKED = 4,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_SUSPENDED = 5,
	ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_STATE_EXITED = 6,
};

typedef struct zero_experimental_construction_process_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t quota_domain;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t process_policy_flags;
	uint64_t audit_cookie;
	uint64_t abi_identity;
	uint64_t reserved1;
} zero_experimental_construction_process_create_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_CREATE_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_construction_process_inspect_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint32_t state;
	uint32_t reserved1;
	uint64_t process_identity;
	uint64_t audit_cookie;
	uint64_t reserved2[3];
} zero_experimental_construction_process_inspect_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_INSPECT_DESCRIPTOR_SIZE 64U

typedef struct zero_experimental_construction_thread_create_request {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t process;
	uint64_t instruction_pointer;
	uint64_t stack_pointer;
	uint64_t stack_base;
	uint64_t stack_size;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
	uint64_t initial_argument0;
	uint64_t initial_argument1;
	uint64_t fs_base;
} zero_experimental_construction_thread_create_request_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE 96U

typedef struct zero_experimental_construction_quota_domain_create_descriptor {
	uint32_t size;
	uint16_t version;
	uint16_t flags;
	uint64_t reserved0;
	uint64_t parent_domain;
	uint64_t child_domain_quota;
	uint64_t process_quota;
	uint64_t thread_quota;
	uint64_t cap_entry_quota;
	uint64_t committed_page_quota;
	uint64_t endpoint_fixed_byte_quota;
	uint64_t queued_message_byte_quota;
	uint64_t waiter_quota;
	uint64_t deadline_quota;
	uint64_t futex_registration_quota;
	uint64_t rights;
	uint32_t capability_flags;
	uint32_t reserved1;
	uint64_t audit_cookie;
	uint64_t reserved2;
} zero_experimental_construction_quota_domain_create_descriptor_t;

#define ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_CREATE_DESCRIPTOR_SIZE \
	136U

/*
 * Construction ABI epoch 4：bootstrap attachment_list。
 *
 * epoch 4 删除 FWTB snapshot attachment；root 的固件输入是 FWMW
 * （firmware window capability）。root 必须按 key 查询，不假设 entry
 * 数量或顺序。
 */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAGIC UINT32_C(0x5a414c54) /* 'ZALT' */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_VERSION 1U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_ENTRIES 8U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_BYTES 4096U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE UINT32_C(0x45534142) /* 'BASE' */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWMW UINT32_C(0x574d5746) /* 'FWMW' */
/*
 * RPRT：root 的终止自述槽位。Kernel 建 object、映射进 root、不给 capability；
 * root 写自由文本，Kernel 在 main thread 终止时读一次并作为 terminal evidence 输出。
 * 布局：offset 0 是 u64 size（release 最后写），其后是 size 个字节的文本。
 * 容量由启动描述固定；Kernel 只校验 0 < size <= capacity - 8，不解析文本。
 */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_RPRT UINT32_C(0x54525052) /* 'RPRT' */
#define ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_BYTES 16384U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_SIZE_OFFSET 0U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET 8U
#define ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT (UINT32_C(1) << 0)

typedef struct zero_experimental_construction_bootstrap_attachment_list {
	uint32_t magic;
	uint16_t version;
	uint16_t flags;
	uint32_t size;
	uint16_t entry_count;
	uint16_t reserved0;
	uint32_t crc32;
	uint32_t reserved1;
} zero_experimental_construction_bootstrap_attachment_list_t;

typedef struct zero_experimental_construction_bootstrap_attachment {
	uint32_t key;
	uint8_t flags;
	uint8_t reserved0;
	uint16_t reserved1;
	uint32_t offset;
	uint32_t length;
} zero_experimental_construction_bootstrap_attachment_t;

typedef struct zero_experimental_construction_bootstrap_attachment_payload {
	uint16_t version;
	uint16_t size;
	uint32_t flags;
} zero_experimental_construction_bootstrap_attachment_payload_t;

typedef struct zero_experimental_construction_bootstrap_base_payload {
	zero_experimental_construction_bootstrap_attachment_payload_t header;
	uint64_t process_self;
	uint64_t thread_self;
	uint64_t root_quota_domain;
	uint64_t boot_timestamp_ns;
	uint64_t boot_generation;
	uint64_t page_size;
	uint64_t user_vaddr_min;
	uint64_t user_vaddr_max;
	uint64_t audit_cookie;
	uint64_t bundle_address;
	uint64_t bundle_bytes;
	uint64_t reserved[2];
} zero_experimental_construction_bootstrap_base_payload_t;

typedef struct zero_experimental_construction_bootstrap_firmware_window_payload {
	zero_experimental_construction_bootstrap_attachment_payload_t header;
	uint64_t handle;
	uint32_t region_count;
	uint32_t flags;
	/* RSDP 的物理地址；只作为 window 内的查找键，不是可映射 authority。 */
	uint64_t rsdp_physical;
	uint64_t reserved;
} zero_experimental_construction_bootstrap_firmware_window_payload_t;

typedef struct zero_experimental_construction_bootstrap_root_report_payload {
	zero_experimental_construction_bootstrap_attachment_payload_t header;
	uint64_t address;
	uint64_t capacity;
} zero_experimental_construction_bootstrap_root_report_payload_t;

typedef struct zero_experimental_construction_bootstrap_facts {
	uint64_t process_self;
	uint64_t thread_self;
	uint64_t root_quota_domain;
	uint64_t boot_timestamp_ns;
	uint64_t boot_generation;
	uint64_t page_size;
	uint64_t user_vaddr_min;
	uint64_t user_vaddr_max;
	uint64_t audit_cookie;
	uint64_t bundle_address;
	uint64_t bundle_bytes;
} zero_experimental_construction_bootstrap_facts_t;

static inline uint32_t zero_experimental_construction_crc32_update(
		uint32_t crc, const void *data, size_t length) {
	const uint8_t *bytes = (const uint8_t *)data;
	for(size_t i = 0; i < length; i++) {
		crc ^= bytes[i];
		for(unsigned bit = 0; bit < 8; bit++) {
			if(crc & 1)
				crc = (crc >> 1) ^ UINT32_C(0xedb88320);
			else
				crc >>= 1;
		}
	}
	return crc;
}

static inline uint32_t zero_experimental_construction_crc32(
		const void *data, size_t length) {
	return ~zero_experimental_construction_crc32_update(
		UINT32_C(0xffffffff), data, length);
}

/* CRC 覆盖 list header（crc32 字段置 0）+ entries + 内联 payloads。 */
static inline uint32_t zero_experimental_construction_bootstrap_crc(
		const void *buffer, size_t size) {
	const uint8_t *bytes = (const uint8_t *)buffer;
	size_t crc_offset = offsetof(
		zero_experimental_construction_bootstrap_attachment_list_t, crc32);
	if(size < crc_offset + sizeof(uint32_t))
		return 0;
	uint32_t crc = UINT32_C(0xffffffff);
	uint32_t zero = 0;
	crc = zero_experimental_construction_crc32_update(crc, bytes, crc_offset);
	crc = zero_experimental_construction_crc32_update(crc, &zero, sizeof(zero));
	crc = zero_experimental_construction_crc32_update(crc,
		bytes + crc_offset + sizeof(uint32_t),
		size - crc_offset - sizeof(uint32_t));
	return ~crc;
}

static inline const void *zero_experimental_construction_bootstrap_find(
		const void *buffer, uint32_t key, uint32_t *out_length) {
	const zero_experimental_construction_bootstrap_attachment_list_t *list
		= (const zero_experimental_construction_bootstrap_attachment_list_t *)
			buffer;
	const uint8_t *bytes = (const uint8_t *)buffer;
	for(uint16_t i = 0; i < list->entry_count; i++) {
		const zero_experimental_construction_bootstrap_attachment_t *entry
			= &((const zero_experimental_construction_bootstrap_attachment_t *)
				(bytes + sizeof(*list)))[i];
		if(entry->key == key) {
			if(out_length) *out_length = entry->length;
			return bytes + entry->offset;
		}
	}
	return NULL;
}

/*
 * 取 RPRT。返回 0 表示存在且合法；-1 表示缺失或字段不合规（缺失不是错误，
 * 调用方应把它当作"这次启动没有自述槽位"）。
 */
static inline int zero_experimental_construction_bootstrap_root_report(
		const void *buffer, size_t size, uint64_t *out_address,
		uint64_t *out_capacity) {
	const zero_experimental_construction_bootstrap_root_report_payload_t *report
		= (const zero_experimental_construction_bootstrap_root_report_payload_t *)
			zero_experimental_construction_bootstrap_find(buffer,
				ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_RPRT, NULL);
	if(!report || !out_address || !out_capacity)
		return -1;
	if(report->header.size < sizeof(*report)
			|| report->capacity < ZERO_EXPERIMENTAL_CONSTRUCTION_ROOT_REPORT_TEXT_OFFSET + 1
			|| (report->address & 7) || report->address == 0)
		return -1;
	if(report->address < ZERO_USER_VADDR_MIN || report->address >= ZERO_USER_VADDR_MAX
			|| report->capacity > ZERO_USER_VADDR_MAX - report->address)
		return -1;
	*out_address = report->address;
	*out_capacity = report->capacity;
	(void)size;
	return 0;
}

static inline int zero_experimental_construction_bootstrap_validate(
		const void *buffer, size_t size) {
	const zero_experimental_construction_bootstrap_attachment_list_t *list
		= (const zero_experimental_construction_bootstrap_attachment_list_t *)
			buffer;
	const uint8_t *bytes = (const uint8_t *)buffer;
	if(!list || size < sizeof(*list)
			|| size > ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_BYTES)
		return -1;
	if(list->magic != ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAGIC
			|| list->version != ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_VERSION
			|| list->flags != 0 || list->reserved0 != 0 || list->reserved1 != 0
			|| list->size != size || list->entry_count == 0
			|| list->entry_count
				> ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_MAX_ENTRIES)
		return -1;
	size_t entries_end = sizeof(*list)
		+ (size_t)list->entry_count * sizeof(
			zero_experimental_construction_bootstrap_attachment_t);
	if(entries_end > size)
		return -1;
	size_t payload_start = (entries_end + 7) & ~(size_t)7;
	if(payload_start > size)
		return -1;
	const zero_experimental_construction_bootstrap_attachment_t *entries
		= (const zero_experimental_construction_bootstrap_attachment_t *)
			(bytes + sizeof(*list));
	for(uint16_t i = 0; i < list->entry_count; i++) {
		const zero_experimental_construction_bootstrap_attachment_t *entry
			= &entries[i];
		if(entry->key == 0 || entry->flags != 0 || entry->reserved0 != 0
				|| entry->reserved1 != 0 || (entry->offset & 7)
				|| entry->offset < payload_start
				|| entry->length
					< sizeof(zero_experimental_construction_bootstrap_attachment_payload_t)
				|| entry->offset > size || entry->length > size - entry->offset)
			return -1;
		const zero_experimental_construction_bootstrap_attachment_payload_t *payload
			= (const zero_experimental_construction_bootstrap_attachment_payload_t *)
				(bytes + entry->offset);
		if(payload->version != 1
				|| payload->size
					< sizeof(zero_experimental_construction_bootstrap_attachment_payload_t)
				|| payload->size > entry->length)
			return -1;
		for(uint16_t j = 0; j < i; j++) {
			const zero_experimental_construction_bootstrap_attachment_t *other
				= &entries[j];
			if(other->key == entry->key
					|| (other->offset < entry->offset + entry->length
						&& entry->offset < other->offset + other->length))
				return -1;
		}
	}
	if(list->crc32 != zero_experimental_construction_bootstrap_crc(buffer, size))
		return -1;
	const zero_experimental_construction_bootstrap_base_payload_t *base = NULL;
	for(uint16_t i = 0; i < list->entry_count; i++) {
		if(entries[i].key != ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE)
			continue;
		if(base) return -1;
		base = (const zero_experimental_construction_bootstrap_base_payload_t *)
			(bytes + entries[i].offset);
		if(entries[i].length < sizeof(*base) || base->header.size < sizeof(*base))
			return -1;
	}
	if(!base || !base->process_self || !base->thread_self
			|| !base->root_quota_domain || !base->page_size
			|| (base->page_size & (base->page_size - 1))
			|| base->user_vaddr_min >= base->user_vaddr_max
			|| !base->audit_cookie)
		return -1;
	if((base->bundle_address == 0) != (base->bundle_bytes == 0))
		return -1;
	if(base->bundle_address
			&& ((base->bundle_address & (base->page_size - 1))
				|| base->bundle_address < base->user_vaddr_min
				|| base->bundle_address >= base->user_vaddr_max
				|| base->bundle_bytes
					> base->user_vaddr_max - base->bundle_address))
		return -1;
	const zero_experimental_construction_bootstrap_firmware_window_payload_t *fw
		= NULL;
	for(uint16_t i = 0; i < list->entry_count; i++) {
		if(entries[i].key
				!= ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_FWMW)
			continue;
		if(fw) return -1;
		fw = (const zero_experimental_construction_bootstrap_firmware_window_payload_t *)
			(bytes + entries[i].offset);
		if(entries[i].length < sizeof(*fw) || fw->header.size < sizeof(*fw))
			return -1;
	}
	if(fw && !(fw->flags & ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_FLAG_ABSENT)
			&& (!fw->handle || !fw->region_count))
		return -1;
	return 0;
}

static inline int zero_experimental_construction_bootstrap_open(
		const void *buffer, size_t size,
		zero_experimental_construction_bootstrap_facts_t *out_facts) {
	if(!out_facts
			|| zero_experimental_construction_bootstrap_validate(buffer, size) != 0)
		return -1;
	const zero_experimental_construction_bootstrap_base_payload_t *base
		= (const zero_experimental_construction_bootstrap_base_payload_t *)
			zero_experimental_construction_bootstrap_find(buffer,
				ZERO_EXPERIMENTAL_CONSTRUCTION_BOOTSTRAP_ATTACHMENT_BASE, NULL);
	*out_facts = (zero_experimental_construction_bootstrap_facts_t) {
		.process_self = base->process_self,
		.thread_self = base->thread_self,
		.root_quota_domain = base->root_quota_domain,
		.boot_timestamp_ns = base->boot_timestamp_ns,
		.boot_generation = base->boot_generation,
		.page_size = base->page_size,
		.user_vaddr_min = base->user_vaddr_min,
		.user_vaddr_max = base->user_vaddr_max,
		.audit_cookie = base->audit_cookie,
		.bundle_address = base->bundle_address,
		.bundle_bytes = base->bundle_bytes,
	};
	return 0;
}

static_assert(sizeof(zero_experimental_construction_process_create_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_construction_process_create_descriptor_t,
	quota_domain) == 16);
static_assert(offsetof(zero_experimental_construction_process_create_descriptor_t,
	abi_identity) == 48);
static_assert(sizeof(zero_experimental_construction_process_inspect_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_INSPECT_DESCRIPTOR_SIZE);
static_assert(offsetof(zero_experimental_construction_process_inspect_descriptor_t,
	state) == 16);
static_assert(offsetof(zero_experimental_construction_process_inspect_descriptor_t,
	process_identity) == 24);
static_assert(sizeof(zero_experimental_construction_thread_create_request_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_THREAD_CREATE_REQUEST_SIZE);
static_assert(alignof(zero_experimental_construction_thread_create_request_t)
	== 8);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	process) == 16);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	rights) == 56);
static_assert(offsetof(zero_experimental_construction_thread_create_request_t,
	fs_base) == 88);
static_assert(sizeof(
	zero_experimental_construction_quota_domain_create_descriptor_t)
	== ZERO_EXPERIMENTAL_CONSTRUCTION_QUOTA_DOMAIN_CREATE_DESCRIPTOR_SIZE);
static_assert(offsetof(
	zero_experimental_construction_quota_domain_create_descriptor_t,
	parent_domain) == 16);
static_assert(offsetof(
	zero_experimental_construction_quota_domain_create_descriptor_t,
	rights) == 104);
static_assert(sizeof(zero_experimental_construction_bootstrap_attachment_list_t)
	== 24);
static_assert(offsetof(zero_experimental_construction_bootstrap_attachment_list_t,
	crc32) == 16);
static_assert(sizeof(zero_experimental_construction_bootstrap_attachment_t)
	== 16);
static_assert(sizeof(zero_experimental_construction_bootstrap_attachment_payload_t)
	== 8);
static_assert(sizeof(zero_experimental_construction_bootstrap_base_payload_t)
	== 112);
static_assert(offsetof(zero_experimental_construction_bootstrap_base_payload_t,
	process_self) == 8);
static_assert(offsetof(zero_experimental_construction_bootstrap_base_payload_t,
	bundle_address) == 80);
static_assert(sizeof(zero_experimental_construction_bootstrap_facts_t) == 88);
static_assert(sizeof(zero_experimental_construction_bootstrap_root_report_payload_t) == 24);
