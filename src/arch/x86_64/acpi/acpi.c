#include <acpi/acpi.h>

#include <acpi/dmar.h>
#include <acpi/table.h>

#include <kernel/panic.h>

/*
 * Kernel 只消费静态固件表：RSDP/XSDT、MADT、MCFG、DMAR、HPET。
 * 不加载 AML、不建 namespace、不解释 operation region，也不做电源管理。
 * PCI 拓扑发现已从 Kernel 移除，其职责属于用户态设备服务；
 * 缺口与后续契约见 doc/status/current_todo.md 的 DSN-004 条目。
 */
void acpi_init(void) {
	int ret = acpi_tables_init();
	if(ret != 0)
		panic("acpi: boot environment table handoff failed: %d", ret);
	dmar_runtime_capture();
}
