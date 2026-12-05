#include <string.h>

#include <efi/initrd_path.h>

#include "test.h"

/*
 * 设备路径是规范固定布局：vendor 节点（4 字节头 + 16 字节 GUID）+ 结束节点。
 * 这里逐字节断言，因为 locate_device_path 找不到 provider 时不会告诉你"路径哪个字节错了"。
 */
static bool initrd_path_layout_test(void) {
	uint8_t path[32];
	for(size_t i = 0; i < sizeof(path); i++) path[i] = 0xa5;
	size_t written = efi_initrd_media_path(path, sizeof(path));
	TEST_CHECK(written == 24);
	TEST_CHECK(path[0] == 0x04);   /* Type: Media */
	TEST_CHECK(path[1] == 0x03);   /* SubType: Vendor */
	TEST_CHECK(path[2] == 20);     /* Length：只覆盖 vendor 节点 */
	TEST_CHECK(path[3] == 0);
	/* GUID 5568e427-68fc-4f3d-ac74-2bc35fa79c73，字段按小端落盘。 */
	const uint8_t guid[16] = {
		0x27, 0xe4, 0x68, 0x55, 0xfc, 0x68, 0x3d, 0x4f,
		0xac, 0x74, 0x2b, 0xc3, 0x5f, 0xa7, 0x9c, 0x73,
	};
	for(size_t i = 0; i < sizeof(guid); i++) TEST_CHECK(path[4 + i] == guid[i]);
	TEST_CHECK(path[20] == 0x7f);  /* End of entire device path */
	TEST_CHECK(path[21] == 0xff);
	TEST_CHECK(path[22] == 4);
	TEST_CHECK(path[23] == 0);
	/* 越界不能写：剩余字节保持原值。 */
	for(size_t i = 24; i < sizeof(path); i++) TEST_CHECK(path[i] == 0xa5);
	/* 缓冲区不足返回 0，且不写任何字节。 */
	TEST_CHECK(efi_initrd_media_path(path, 23) == 0);
	TEST_CHECK(path[0] == 0x04);
	return true;
}

bool efi_initrd_path_test(void) {
	TEST_CHECK(initrd_path_layout_test());
	return true;
}
