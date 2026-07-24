#pragma once

#include <utils/debug.h>
#include <mm/pmem.h>

/*  全局寄存器  */
#define AHCI_CAP 0x00
#define AHCI_GHC 0x04
#define AHCI_IS 0x08
#define AHCI_PI 0x0C
#define AHCI_VS 0x10
#define AHCI_CAP2 0x24
#define AHCI_BOHC 0x28

#define AHCI_GHC_AE BIT(31)
#define AHCI_GHC_IE BIT(1)
#define AHCI_GHC_HR BIT(0)
#define AHCI_CAP2_BOH BIT(0)
#define AHCI_BOHC_BOS BIT(0)
#define AHCI_BOHC_OOS BIT(1)
#define AHCI_BOHC_BB BIT(4)

#define AHCI_CAP_NP(cap) (((cap) >> 0) & 0x1f)
#define AHCI_CAP_S64A(cap) ((cap) & BIT(31))
#define AHCI_CAP_SAM(cap) ((cap) & BIT(18))
#define AHCI_CAP_SSS(cap) ((cap) & BIT(20))
#define AHCI_CAP_NCS(cap) ((((cap) >> 8) & 0x1f) + 1)

/*  端口寄存器 (端口基址为 0x100 + port * 0x80)  */
#define AHCI_PxCLB 0x00
#define AHCI_PxCLBU 0x04
#define AHCI_PxFB 0x08
#define AHCI_PxFBU 0x0C
#define AHCI_PxIS 0x10
#define AHCI_PxIE 0x14
#define AHCI_PxCMD 0x18
#define AHCI_PxTFD 0x20
#define AHCI_PxSIG 0x24
#define AHCI_PxSSTS 0x28
#define AHCI_PxSCTL 0x2C
#define AHCI_PxSERR 0x30		//	对指定位写1来清零
#define AHCI_PxSACT 0x34
#define AHCI_PxCI 0x38

#define AHCI_PxCMD_ST BIT(0)
#define AHCI_PxCMD_FRE BIT(4)
#define AHCI_PxCMD_CR BIT(15)
#define AHCI_PxCMD_FR BIT(14)
#define AHCI_PxCMD_ATAPI BIT(24)
#define AHCI_PxCMD_ICC_ACTIVE (0x01u << 28)

#define AHCI_PxSSTS_DET_MASK 0x0f
#define AHCI_PxSSTS_DET_NODEV 0x00
#define AHCI_PxSSTS_DET_PHY_READY 0x03

#define AHCI_PxTFD_ERR BIT(0)
#define AHCI_PxTFD_DRQ BIT(3)
#define AHCI_PxTFD_BSY BIT(7)

#define FIS_TYPE_REG_H2D 0x27
#define FIS_TYPE_REG_D2H 0x34
#define FIS_TYPE_DMA_ACT 0x39
#define FIS_TYPE_DMA_SETUP 0x41
#define FIS_TYPE_PIO_SETUP 0x5F

#define ATA_CMD_IDENTIFY 0xEC
#define ATA_CMD_READ_DMA_EXT 0x25
#define ATA_CMD_WRITE_DMA_EXT 0x35

#define AHCI_MAX_PORTS 32
#define AHCI_MAX_SLOTS 32

#define AHCI_CMDLIST_MEM_SIZE (1024)
#define AHCI_RxFIS_MEM_SIZE (256)
#define AHCI_CMDTABLE_MEM_SIZE (256)

typedef struct {
	/* All backing comes from SLUB_DMA32 and is range-checked before publish. */
	uint32_t cl_paddr;
	uint32_t rx_fis_paddr;
	/* Published before PxCI: these buffers are then owned by this port. */
	uint32_t cmd_table_paddr;
	uint32_t identify_paddr;
} ahci_port_data_t;

typedef struct {
	uintptr_t mmio_base;
	uint32_t quirks;
	bool supports_64bit_dma;
	ahci_port_data_t port_data[AHCI_MAX_PORTS];
} ahci_ctrl_t;

static inline void ahci_chead_write_cfl(void *cl, int slot, uint32_t v) {
	uint32_t *p = (uint32_t *)cl + slot * 8;
	*p = (*p & ~0x1f) | (v & 0x1f);
}

static inline void ahci_chead_write_atapi(void *cl, int slot, uint32_t v) {
	uint32_t *p = (uint32_t *)cl + slot * 8;
	*p = (*p & ~(1 << 5)) | ((v & 1) << 5);
}

static inline void ahci_chead_write_write(void *cl, int slot, uint32_t v) {
	uint32_t *p = (uint32_t *)cl + slot * 8;
	*p = (*p & ~(1 << 6)) | ((v & 1) << 6);
}

static inline void ahci_chead_write_prdtl(void *cl, int slot, uint32_t v) {
	uint32_t *p = (uint32_t *)cl + slot * 8;
	*p = (*p & ~(0xffff << 16)) | ((v & 0xffff) << 16);
}

static inline void ahci_chead_write_ctba_lo(void *cl, int slot, uint32_t v) {
	((uint32_t *)cl)[slot * 8 + 2] = v;
}

static inline void ahci_chead_write_ctba_hi(void *cl, int slot, uint32_t v) {
	((uint32_t *)cl)[slot * 8 + 3] = v;
}

typedef struct __packed {
	uint32_t dba_lo;
	uint32_t dba_hi;
	uint32_t reserved;
	uint32_t dbc;
} ahci_prdt_t;

typedef struct __packed {
	uint8_t cfis[64];
	uint8_t acmd[16];
	uint8_t reserved[48];
	ahci_prdt_t prdt[];
} ahci_cmd_table_t;

typedef struct __packed {
	uint8_t fis_type;
	uint8_t pmport : 4;
	uint8_t rsv0 : 3;
	uint8_t c : 1;
	uint8_t command;
	uint8_t featurel;
	uint8_t lba0;
	uint8_t lba1;
	uint8_t lba2;
	uint8_t device;
	uint8_t lba3;
	uint8_t lba4;
	uint8_t lba5;
	uint8_t featureh;
	uint8_t countl;
	uint8_t counth;
	uint8_t icc;
	uint8_t control;
	uint8_t reserved[4];
} ahci_fis_reg_h2d_t;
