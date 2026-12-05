#include <string.h>

#include <efi/load_file2.h>

#include "test.h"

/*
 * 用假的 boot services 直接测 File2 取字节这段逻辑。
 * provider 缺失 / 尺寸越界 / 读回不一致三种失败都必须能被观察到，
 * 否则 PXE 路径坏了只会表现成"启动卡住"，查不到原因。
 */
typedef struct {
	uint64_t locate_calls;
	uint64_t open_calls;
	uint64_t allocate_calls;
	uint64_t free_calls;
	uint64_t load_calls;
	efi_status_t locate_result;
	efi_status_t second_read_result;
	uint8_t last_boot_policy;
	bool path_seen;
	size_t reported_length;
	const uint8_t *payload;
} fake_state_t;

static fake_state_t fake;

#define FAKE_PAYLOAD_BYTES 4096u
static uint8_t payload[FAKE_PAYLOAD_BYTES];
static uint8_t buffer[FAKE_PAYLOAD_BYTES] __attribute__((aligned(4096)));

static efi_status_t EFIAPI fake_locate_device_path(guid_t *guid, void **path,
		efi_handle_t *device) {
	(void)guid;
	fake.locate_calls++;
	if(EFI_ERROR(fake.locate_result)) return fake.locate_result;
	/* walk 保持指向结束节点：与真实 locate_device_path 的"前进到剩余路径"一致。 */
	*device = (efi_handle_t)(uintptr_t)0x1234;
	fake.path_seen = *path != NULL;
	return EFI_SUCCESS;
}

static efi_load_file2_protocol_t fake_file2;
static efi_status_t EFIAPI fake_load_file(efi_load_file2_protocol_t *this,
		efi_device_path_header_t *path, uint8_t boot_policy, size_t *size,
		void *out) {
	(void)this;
	(void)path;
	fake.load_calls++;
	fake.last_boot_policy = boot_policy;
	if(!out) {
		*size = fake.reported_length;
		return EFI_BUFFER_TOO_SMALL;
	}
	if(EFI_ERROR(fake.second_read_result)) return fake.second_read_result;
	memcpy(out, fake.payload, *size);
	return EFI_SUCCESS;
}

static efi_status_t EFIAPI fake_open_protocol(efi_handle_t handle, guid_t *guid,
		void **interface, efi_handle_t agent, efi_handle_t controller,
		uint32_t attributes) {
	(void)handle; (void)guid; (void)agent; (void)controller; (void)attributes;
	fake.open_calls++;
	fake_file2.load_file = fake_load_file;
	*interface = &fake_file2;
	return EFI_SUCCESS;
}

static efi_status_t EFIAPI fake_allocate_pages(enum efi_allocation_type_t type,
		enum efi_memory_type_t memory_type, uint64_t count, void **out) {
	(void)type; (void)memory_type;
	fake.allocate_calls++;
	TEST_CHECK(count == 1);
	*out = buffer;
	return EFI_SUCCESS;
}

static efi_status_t EFIAPI fake_free_pages(void *addr, uint64_t count) {
	(void)addr; (void)count;
	fake.free_calls++;
	return EFI_SUCCESS;
}

static void reset_fake(efi_status_t locate_result, size_t length,
		efi_status_t second_read_result) {
	for(size_t i = 0; i < sizeof(fake); i++) ((uint8_t *)&fake)[i] = 0;
	for(size_t i = 0; i < sizeof(payload); i++) payload[i] = (uint8_t)(i * 7);
	for(size_t i = 0; i < sizeof(buffer); i++) buffer[i] = 0;
	fake.locate_result = locate_result;
	fake.reported_length = length;
	fake.second_read_result = second_read_result;
	fake.payload = payload;
}

static void fill_services(efi_boot_services_t *services) {
	for(size_t i = 0; i < sizeof(*services); i++) ((uint8_t *)services)[i] = 0;
	services->locate_device_path = fake_locate_device_path;
	services->open_protocol = fake_open_protocol;
	services->allocate_pages = fake_allocate_pages;
	services->free_pages = fake_free_pages;
}

static bool file2_success_test(void) {
	reset_fake(0, FAKE_PAYLOAD_BYTES, 0);
	efi_boot_services_t services;
	fill_services(&services);
	const void *bytes = NULL;
	size_t length = 0;
	uintptr_t physical = 0;
	uint64_t pages = 0;
	TEST_CHECK(efi_load_file2_capture(&services, (efi_handle_t)0x99,
		FAKE_PAYLOAD_BYTES, &bytes, &length, &physical, &pages) == 0);
	TEST_CHECK(bytes == buffer);
	TEST_CHECK(physical == (uintptr_t)buffer);
	TEST_CHECK(length == FAKE_PAYLOAD_BYTES);
	TEST_CHECK(pages == 1);
	TEST_CHECK(fake.load_calls == 2);
	TEST_CHECK(fake.allocate_calls == 1);
	TEST_CHECK(fake.path_seen);
	TEST_CHECK(fake.last_boot_policy == 0);
	TEST_CHECK(memcmp(buffer, payload, FAKE_PAYLOAD_BYTES) == 0);
	return true;
}

static bool file2_provider_absent_test(void) {
	reset_fake(EFI_NOT_FOUND, FAKE_PAYLOAD_BYTES, 0);
	efi_boot_services_t services;
	fill_services(&services);
	const void *bytes = NULL;
	size_t length = 0;
	uintptr_t physical = 0;
	uint64_t pages = 0;
	TEST_CHECK(efi_load_file2_capture(&services, (efi_handle_t)0x99,
		FAKE_PAYLOAD_BYTES, &bytes, &length, &physical, &pages) == -ENODEV);
	TEST_CHECK(fake.open_calls == 0);
	TEST_CHECK(fake.allocate_calls == 0);
	return true;
}

static bool file2_oversized_test(void) {
	reset_fake(0, FAKE_PAYLOAD_BYTES * 2, 0);
	efi_boot_services_t services;
	fill_services(&services);
	const void *bytes = NULL;
	size_t length = 0;
	uintptr_t physical = 0;
	uint64_t pages = 0;
	TEST_CHECK(efi_load_file2_capture(&services, (efi_handle_t)0x99,
		FAKE_PAYLOAD_BYTES, &bytes, &length, &physical, &pages) == -EINVAL);
	TEST_CHECK(fake.allocate_calls == 0);
	TEST_CHECK(fake.load_calls == 1);
	return true;
}

static bool file2_short_read_test(void) {
	reset_fake(0, FAKE_PAYLOAD_BYTES, EFI_DEVICE_ERROR);
	efi_boot_services_t services;
	fill_services(&services);
	const void *bytes = NULL;
	size_t length = 0;
	uintptr_t physical = 0;
	uint64_t pages = 0;
	TEST_CHECK(efi_load_file2_capture(&services, (efi_handle_t)0x99,
		FAKE_PAYLOAD_BYTES, &bytes, &length, &physical, &pages) == -EIO);
	TEST_CHECK(fake.allocate_calls == 1);
	TEST_CHECK(fake.free_calls == 1);
	return true;
}

bool efi_load_file2_test(void) {
	TEST_CHECK(file2_success_test());
	TEST_CHECK(file2_provider_absent_test());
	TEST_CHECK(file2_oversized_test());
	TEST_CHECK(file2_short_read_test());
	return true;
}
