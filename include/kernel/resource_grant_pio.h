#pragma once

#include <kernel/process.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * PIO 操作走 resource grant：句柄不再指向 claim 资源，而是 grant。
 *
 * 与 claim 时代的差别只有"句柄是谁"和"范围的合法性由谁判"：
 *   - 范围来自 grant（root 从根空间切出来的 leaf），不再来自设备发布；
 *   - 每次操作在 grant 上记一次 lease，撤销因此有后置条件可查。
 *
 * 宽度/越界/端口溢出的判定放在纯函数里，便于 host 覆盖。
 */

/* 是否允许这次访问；是则给出实际端口号。 */
bool resource_grant_pio_segment_ok(uint16_t base, uint64_t length,
		uint64_t offset, uint32_t width, uint16_t *out_port);

/*
 * 解析句柄：要求 kind == PIO、代际匹配、且句柄带所需的读/写权。
 * 成功返回 slot（用于 lease/unlease），base/length 供分段判定。
 */
int resource_grant_pio_resolve(process_t *process, uint64_t handle,
		uint64_t need_right, uint32_t *out_slot, uint16_t *out_base,
		uint64_t *out_length);

int64_t resource_grant_pio_read(process_t *process, uint64_t handle,
		uint64_t offset, uint32_t width);
int64_t resource_grant_pio_write(process_t *process, uint64_t handle,
		uint64_t offset, uint32_t width, uint32_t value);
