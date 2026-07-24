#pragma once

//  n属于[0, 3]
#define REG_GMBUSn(n) (0xc5100 + (n) * 4)

// ---------------- GMBUS0 (端口选择) ----------------
#define GMBUS0_PORT_MASK 0x1f
#define GMBUS0_PORT_DDI_C 4
#define GMBUS0_PORT_DDI_B 5
#define GMBUS0_PORT_DDI_D 6

// ---------------- GMBUS1 (命令/控制) ----------------
// 高位控制字段
#define GMBUS1_SW_CLR_INT BIT(31)		 // 清除中断
#define GMBUS1_SW_RDY BIT(30)				 // 软件就绪
#define GMBUS1_ENT BIT(29)					 // 启用硬件超时
// BIT(28) 未使用（原驱动未设置过,保留）
#define GMBUS1_CYCLE_STOP BIT(27)		// 停止位
#define GMBUS1_CYCLE_INDEX BIT(26)	// 索引模式（带寄存器偏移的传输）
#define GMBUS1_CYCLE_WAIT BIT(25)		// 等待模式
// [24:16] 传输总字节数
#define GMBUS1_TOTAL_BYTES_SHIFT 16
// [15:8] 从设备内部 index/register offset
#define GMBUS1_SLAVE_INDEX_SHIFT 8
// [7:1] 7-bit I2C slave address
#define GMBUS1_SLAVE_ADDR_SHIFT 1
// [0] 读写方向
#define GMBUS1_SLAVE_READ BIT(0)	// 读操作（置0为写）

#define GMBUS1_CYCLE_FLAGS_READ                                                \
	(GMBUS1_SW_RDY | GMBUS1_ENT | GMBUS1_CYCLE_STOP                              \
	 | GMBUS1_CYCLE_INDEX | GMBUS1_CYCLE_WAIT | GMBUS1_SLAVE_READ)

// ---------------- GMBUS2 (状态) ----------------
#define GMBUS2_INUSE BIT(15)		// 总线使用中（写1清除）
#define GMBUS2_HW_WAIT BIT(14)	// 硬件等待中
#define GMBUS2_STALL BIT(13)		// 从设备 STALL
#define GMBUS2_HW_RDY BIT(11)		// 硬件就绪（FIFO可读写）
#define GMBUS2_NAK BIT(10)			// 从设备 NAK
#define GMBUS2_ACTIVE BIT(9)		// 总线活动中

#define GMBUS_NR_POLL_MAX 150000
#define GMBUS_MAX_READ_SIZE_ONCE 0x1fc

static inline bool gmbus_ddi_port_valid(uint8_t ddi_port) {
	return ddi_port == GMBUS0_PORT_DDI_B || ddi_port == GMBUS0_PORT_DDI_C
		|| ddi_port == GMBUS0_PORT_DDI_D;
}

static inline uint32_t gmbus_read_command_make(uint8_t slave_addr,
	uint8_t slave_index, uint16_t size) {
	return ((uint32_t)slave_addr << GMBUS1_SLAVE_ADDR_SHIFT)
		| GMBUS1_SLAVE_READ
		| ((uint32_t)slave_index << GMBUS1_SLAVE_INDEX_SHIFT)
		| ((uint32_t)size << GMBUS1_TOTAL_BYTES_SHIFT)
		| GMBUS1_CYCLE_FLAGS_READ;
}

/* mmio 必须是调用者已验证并映射的 Gen9 display register window。 */
int gmbus_read_edid_block(uintptr_t mmio,
													uint8_t ddi_port,
													bool extended_block,
													uint8_t *out);
