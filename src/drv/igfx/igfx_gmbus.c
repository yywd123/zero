#include "igfx_gmbus.h"
#include "igfx_edid.h"

#include <kernel/io.h>
#include <kernel/clocksource.h>

#include <utils/memutils.h>
#include <utils/debug.h>
#include <utils/math_helper.h>

static int gmbus_wait_mask_clear(uintptr_t mmio, uint32_t mask) {
	int retries = GMBUS_NR_POLL_MAX;
	while(mmio_read32(mmio, REG_GMBUSn(2)) & mask) {
		if(--retries <= 0) return -ETIMEDOUT;
	}
	return 0;
}

static int gmbus_wait_mask_set(uintptr_t mmio, uint32_t mask) {
	int retries = GMBUS_NR_POLL_MAX;
	while((mmio_read32(mmio, REG_GMBUSn(2)) & mask) ^ mask) {
		if(--retries <= 0) return -ETIMEDOUT;
	}
	return 0;
}

static int gmbus_select_port(uintptr_t mmio, uint8_t ddi_port) {
	int ret = gmbus_wait_mask_clear(mmio, GMBUS2_INUSE);
	if(ret < 0) return ret;

	mmio_write32(mmio, REG_GMBUSn(0), ddi_port);

	if(mmio_read32(mmio, REG_GMBUSn(2)) & GMBUS2_NAK) {
		mmio_write32(mmio, REG_GMBUSn(1), GMBUS1_SW_CLR_INT);
		mmio_write32(mmio, REG_GMBUSn(1), 0);
		return gmbus_wait_mask_clear(mmio, GMBUS2_ACTIVE);
	}

	return 0;
}

static void gmbus_dump_regs(uintptr_t mmio, const char *tag) {
#ifdef DEBUG
	uint32_t gmbus0, gmbus1, gmbus2, gmbus3;
	gmbus0 = mmio_read32(mmio, REG_GMBUSn(0));
	gmbus1 = mmio_read32(mmio, REG_GMBUSn(1));
	gmbus2 = mmio_read32(mmio, REG_GMBUSn(2));
	gmbus3 = mmio_read32(mmio, REG_GMBUSn(3));

	debug_msg(
			"[GMBUS] %s: GMBUS0=0x%08x GMBUS1=0x%08x GMBUS2=0x%08x GMBUS3=0x%08x\n",
			tag,
			gmbus0,
			gmbus1,
			gmbus2,
			gmbus3);

	if(gmbus2) {
		debug_msg(
				"  GMBUS2 flags: INUSE=%d HW_WAIT=%d STALL=%d HW_RDY=%d NAK=%d ACTIVE=%d\n",
				!!(gmbus2 & GMBUS2_INUSE),
				!!(gmbus2 & GMBUS2_HW_WAIT),
				!!(gmbus2 & GMBUS2_STALL),
				!!(gmbus2 & GMBUS2_HW_RDY),
				!!(gmbus2 & GMBUS2_NAK),
				!!(gmbus2 & GMBUS2_ACTIVE));
	}
#else
	(void)mmio;
	(void)tag;
#endif
}

#define GMBUS_XFER_RECOVERABLE_RETRIES 3

static int gmbus_xfer_read(uintptr_t mmio,
													 uint8_t ddi_port,
													 uint8_t slave_addr,
													 uint8_t reg_offset,
													 uint8_t *buf,
													 uint16_t size) {
	if(!mmio || !gmbus_ddi_port_valid(ddi_port) || slave_addr > 0x7f || !size
		 || size > GMBUS_MAX_READ_SIZE_ONCE || !buf)
		return -EINVAL;

	gmbus_dump_regs(mmio, "r_enter");

	int last_error = -EIO;
	for(int attempt = 0; attempt <= GMBUS_XFER_RECOVERABLE_RETRIES; ++attempt) {
		bool read_complete = false;
		uint16_t buf_offset = 0;

		last_error = gmbus_select_port(mmio, ddi_port);
		if(last_error < 0) {
			memset(buf, 0, size);
			goto release_port;
		}

		gmbus_dump_regs(mmio, "r_after_select");

		uint32_t gmbus1 = gmbus_read_command_make(slave_addr, reg_offset, size);
		mmio_write32(mmio, REG_GMBUSn(1), gmbus1);

		while(buf_offset < size) {
			bool timeout = (gmbus_wait_mask_set(mmio, GMBUS2_HW_RDY) < 0);
			uint32_t gmbus2 = mmio_read32(mmio, REG_GMBUSn(2));

			if(timeout && !(gmbus2 & GMBUS2_NAK)) {
				memset(buf, 0, size);
				last_error = -ETIMEDOUT;
				goto release_port_unrecoverable;
			}

			if(gmbus2 & (GMBUS2_NAK | GMBUS2_STALL)) {
				memset(buf, 0, size);
				last_error = -ENXIO;
				mmio_write32(mmio, REG_GMBUSn(1), GMBUS1_SW_CLR_INT);
				mmio_write32(mmio, REG_GMBUSn(1), 0);
				gmbus_wait_mask_clear(mmio, GMBUS2_ACTIVE);
				goto release_port;
			}

			uint32_t data = mmio_read32(mmio, REG_GMBUSn(3));
			uint32_t chunks = math_min(sizeof(data), (uint32_t)size - buf_offset);
			for(uint32_t i = 0; i < chunks; ++i)
				buf[buf_offset + i] = (data >> (8 * i)) & 0xff;

			buf_offset += chunks;
		}

		read_complete = true;

		last_error = gmbus_wait_mask_clear(mmio, GMBUS2_ACTIVE);
		if(last_error < 0) {
			memset(buf, 0, size);

			read_complete = false;
			goto release_port;
		}

		gmbus_dump_regs(mmio, "r_release_port");

	release_port:
		mmio_write32(mmio, REG_GMBUSn(0), 0);
		mmio_write32(mmio, REG_GMBUSn(2), GMBUS2_INUSE);

		if(read_complete) return 0;
	}

	return last_error;

release_port_unrecoverable:
	mmio_write32(mmio, REG_GMBUSn(0), 0);
	mmio_write32(mmio, REG_GMBUSn(2), GMBUS2_INUSE);
	return last_error;
}

/**
 * gmbus_read_edid_block - 读取一个 EDID 块（128 字节）
 *
 * @mmio:           MMIO 基址
 * @ddi_port:       DDI 端口号
 * @extended_block: false = 块 0（基本块）,true = 块 1（扩展块）
 * @out:            输出缓冲区（至少 128 字节）
 *
 * 返回值:
 *   0         成功
 *   -ENXIO    从设备 NAK/STALL，内部重试耗尽
 *   -ETIMEDOUT 控制器或总线超时
 *   -EINVAL   参数无效
 *
 */
int gmbus_read_edid_block(uintptr_t mmio,
													uint8_t ddi_port,
													bool extended_block,
													uint8_t *out) {
	if(!mmio || !gmbus_ddi_port_valid(ddi_port) || !out) return -EINVAL;

	const uint8_t edid_slave = 0x50;
	uint8_t reg_offset = extended_block ? 0x80 : 0x00;

	return gmbus_xfer_read(mmio, ddi_port, edid_slave, reg_offset, out, 128);
}
