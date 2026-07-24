#include "../src/drv/igfx/igfx_gmbus.h"

#include "test.h"

static bool gmbus_test(void) {
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_B));
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_C));
	TEST_CHECK(gmbus_ddi_port_valid(GMBUS0_PORT_DDI_D));
	TEST_CHECK(!gmbus_ddi_port_valid(0));
	TEST_CHECK(!gmbus_ddi_port_valid(1));
	TEST_CHECK(!gmbus_ddi_port_valid(2));
	TEST_CHECK(!gmbus_ddi_port_valid(3));
	TEST_CHECK(!gmbus_ddi_port_valid(7));

	TEST_CHECK(gmbus_read_command_make(0x50, 0x00, 128)
		== 0x6e8000a1U);
	TEST_CHECK(gmbus_read_command_make(0x50, 0x80, 128)
		== 0x6e8080a1U);

	return true;
}

bool igfx_test(void) {
	TEST_CHECK(gmbus_test());
	return true;
}
