#include <kernel/boot_dump.h>

#include <kernel/apic.h>
#include <kernel/cache.h>
#include <kernel/cpu.h>
#include <kernel/io.h>
#include <kernel/log.h>
#include <kernel/machine_conf.h>
#include <kernel/vtd.h>

#include <acpi/dmar.h>

#include <drv/pci.h>

#include <mm/buddy.h>

#include <uacpi/tables.h>

#include <utils/memutils.h>

#define BOOT_DUMP_PCI_LIMIT 32U

static bool boot_dump_acpi_table_present(const char *signature) {
	uacpi_table table;
	if(uacpi_unlikely_error(uacpi_table_find_by_signature(signature, &table)))
		return false;
	uacpi_table_unref(&table);
	return true;
}

static void boot_dump_print_cpu(void) {
	uint32_t max_basic = io_cpuid_max(CPUID_LEAF_BASIC_MAX);
	uint32_t max_extended = io_cpuid_max(CPUID_LEAF_EXTENDED_MAX);
	uint32_t eax = 0;
	uint32_t ebx = 0;
	uint32_t ecx = 0;
	uint32_t edx = 0;
	char vendor[13] = "unknown";
	if(max_basic != 0) {
		io_cpuid(CPUID_LEAF_BASIC_MAX, &eax, &ebx, &ecx, &edx);
		memcpy(vendor, &ebx, sizeof(ebx));
		memcpy(vendor + 4, &edx, sizeof(edx));
		memcpy(vendor + 8, &ecx, sizeof(ecx));
		vendor[12] = 0;
	}

	uint32_t signature = 0;
	uint32_t features_ecx = 0;
	uint32_t features_edx = 0;
	if(max_basic >= CPUID_LEAF_FEATURES)
		io_cpuid(CPUID_LEAF_FEATURES, &signature, &ebx, &features_ecx,
			&features_edx);
	uint32_t stepping = signature & 0xf;
	uint32_t model = (signature >> 4) & 0xf;
	uint32_t family = (signature >> 8) & 0xf;
	uint32_t extended_model = (signature >> 16) & 0xf;
	uint32_t extended_family = (signature >> 20) & 0xff;
	if(family == 6 || family == 15) model |= extended_model << 4;
	if(family == 15) family += extended_family;

	uint32_t features7_ebx = 0;
	uint32_t features7_ecx = 0;
	uint32_t features7_edx = 0;
	if(max_basic >= CPUID_LEAF_EXTENDED_FEATURES)
		io_cpuid_count(CPUID_LEAF_EXTENDED_FEATURES, 0, &eax, &features7_ebx,
			&features7_ecx, &features7_edx);

	uint32_t extended_ecx = 0;
	uint32_t extended_edx = 0;
	if(max_extended >= CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES)
		io_cpuid(CPUID_LEAF_EXTENDED_PROCESSOR_FEATURES, &eax, &ebx,
			&extended_ecx, &extended_edx);

	printk("boot_dump.v1 guest.cpu vendor=%s family=%u model=%u "
		"stepping=%u signature=%08x\n", vendor, family, model, stepping,
		signature);
	printk("boot_dump.v1 guest.cpuid leaf1_ecx=%08x leaf1_edx=%08x "
		"leaf7_ebx=%08x leaf7_ecx=%08x leaf7_edx=%08x "
		"ext1_ecx=%08x ext1_edx=%08x\n", features_ecx, features_edx,
		features7_ebx, features7_ecx, features7_edx, extended_ecx,
		extended_edx);
}

static void boot_dump_print_pci(void) {
	uint32_t total = 0;
	uint32_t emitted = 0;
	list_node_t *node = NULL;
	list_for_each(node, &g_pci_bus.devices) {
		total++;
		if(emitted >= BOOT_DUMP_PCI_LIMIT) continue;
		pci_device_t *device = container_of(node, pci_device_t, meta.bus_node);
		printk("boot_dump.v1 guest.pci index=%u bdf=%04x:%02x:%02x.%x "
			"vendor=%04x device=%04x class=%02x%02x prog_if=%02x "
			"revision=%02x irq_line=%u irq_pin=%u\n", emitted,
			device->segment, device->bus, device->dev, device->func,
			device->vendor_id, device->device_id, device->class_code,
			device->subclass, device->prog_if, device->revision,
			device->irq_line, device->irq_pin);
		emitted++;
	}
	printk("boot_dump.v1 guest.pci_summary total=%u emitted=%u "
		"limit=%u truncated=%u\n", total, emitted, BOOT_DUMP_PCI_LIMIT,
		total > emitted);
}

void boot_dump_print(void) {
	uint32_t described_cpus = 0;
	uint32_t started_cpus = 0;
	cpu_t *cpu = NULL;
	list_for_each_entry(cpu, &cpu_list, node) {
		described_cpus++;
		if(atomic_load(&cpu->flags, ATOMIC_ACQUIRE) & CPU_STARTED)
			started_cpus++;
	}

	printk("boot dump:\n");
	printk("  CPU and architecture\n");
	printk("boot_dump.v1 guest.begin arch=x86_64 boot=uefi paging=four-level "
		"pdpe1gb=%u\n", !!(g_machine_conf.config0 & MC_0_PDPE1GB));
	boot_dump_print_cpu();
	printk("boot_dump.v1 guest.topology described_cpus=%u "
		"started_cpus=%u bsp_apic_id=%u apic_mode=%s\n", described_cpus,
		started_cpus, apic_get_self_id(),
		apic_uses_x2apic() ? "x2apic" : "xapic");
	printk("  Memory and cache\n");
	printk("boot_dump.v1 guest.memory usable_pages=%lu page_size=%lu "
		"physical_address_bits=%u\n", buddy_total_pages(), (uint64_t)MEM_4K,
		g_machine_conf.physical_address_bits);
	printk("boot_dump.v1 guest.cache line_bytes=%u writeback=%s\n",
		g_machine_conf.cache_line_bytes, x86_cache_writeback_method_name());
	printk("  Firmware tables\n");
	printk("boot_dump.v1 guest.acpi tables=%zu apic=%u fadt=%u mcfg=%u "
		"dmar=%u ivrs=%u\n", (size_t)uacpi_table_count(),
		boot_dump_acpi_table_present("APIC"),
		boot_dump_acpi_table_present("FACP"),
		boot_dump_acpi_table_present("MCFG"),
		boot_dump_acpi_table_present("DMAR"),
		boot_dump_acpi_table_present("IVRS"));
	printk("  IOMMU\n");
	switch(dmar_runtime_state()) {
	case DMAR_RUNTIME_CAPABILITY_ONLY: {
		const dmar_topology_t *dmar = dmar_runtime_topology();
		const dmar_capability_snapshot_t *capabilities =
			dmar_runtime_capabilities();
		vtd_activation_receipt_t activation;
		vtd_runtime_state_t runtime = vtd_runtime_state();
		bool active = runtime == VTD_RUNTIME_ACTIVE
			&& vtd_runtime_activation_receipt_read(&activation) == 0;
		printk("boot_dump.v1 guest.dmar parsed=1 haw=%u flags=%02x "
			"drhds=%u rmrrs=%u proof_supported=%u\n",
			dmar->host_address_width, dmar->flags, dmar->drhd_count,
			dmar->rmrr_count, dmar->proof_supported);
		for(size_t i = 0; i < capabilities->drhd_count; i++) {
			const dmar_drhd_capability_t *unit = &capabilities->drhds[i];
			printk("boot_dump.v1 guest.vtd_unit index=%lu segment=%04x "
				"register_base=%016lx ver=%08x cap=%016lx ecap=%016lx "
				"translation_enabled=%u\n", i, unit->segment,
				unit->register_base, unit->version, unit->capability,
				unit->extended_capability,
				active && (activation.final_translation_enabled_mask & BIT(i)));
		}
		if(active)
			printk("boot_dump.v1 guest.iommu implementation=deny-all "
				"state=active units=%u translation=enabled "
				"fault_ready=%08x root_committed=%08x root_readback=%08x "
				"tes=%08x final_tes=%08x interrupt_remapping=unsupported\n",
				capabilities->drhd_count, activation.fault_ready_mask,
				activation.root_committed_mask,
				activation.root_installed_mask,
				activation.translation_enabled_mask,
				activation.final_translation_enabled_mask);
		else
			printk("boot_dump.v1 guest.iommu implementation=capability-only "
				"state=%u units=%u translation=disabled "
				"interrupt_remapping=unsupported\n", runtime,
				capabilities->drhd_count);
		if(active)
			printk("boot_dump.v1 guest.vtd_receipt state=active "
				"fault_attempted=%08x fault_ready=%08x "
				"root_committed=%08x root_installed=%08x "
				"te_command=%08x te_first=%08x te_final=%08x quarantine=%u\n",
				activation.fault_unmask_attempted_mask,
				activation.fault_ready_mask,
				activation.root_committed_mask,
				activation.root_installed_mask,
				activation.translation_command_mask,
				activation.translation_enabled_mask,
				activation.final_translation_enabled_mask,
				activation.quarantine_required);
		const vtd_activation_plan_t *plan = vtd_runtime_activation_plan();
		if(plan && active)
			printk("boot_dump.v1 guest.vtd_plan state=active mode=legacy "
				"units=%u requesters=%u blocked_pages_per_unit=%u "
				"translation=enabled\n", plan->unit_count,
				plan->requester_count, VTD_BLOCKED_TABLE_PAGES);
		else if(plan)
			printk("boot_dump.v1 guest.vtd_plan state=ready mode=legacy "
				"units=%u requesters=%u blocked_pages_per_unit=%u "
				"translation=disabled\n", plan->unit_count,
				plan->requester_count, VTD_BLOCKED_TABLE_PAGES);
		else if(vtd_runtime_plan_state()
				== VTD_PLAN_REJECTED_CACHE_MAINTENANCE)
			printk("boot_dump.v1 guest.vtd_plan state=rejected "
				"reason=cache-maintenance-unavailable translation=disabled\n");
		else
			printk("boot_dump.v1 guest.vtd_plan state=rejected "
				"reason=unsupported translation=disabled\n");
		break;
	}
	case DMAR_RUNTIME_TOPOLOGY_ONLY: {
		const dmar_topology_t *dmar = dmar_runtime_topology();
		printk("boot_dump.v1 guest.dmar parsed=1 haw=%u flags=%02x "
			"drhds=%u rmrrs=%u proof_supported=%u\n",
			dmar->host_address_width, dmar->flags, dmar->drhd_count,
			dmar->rmrr_count, dmar->proof_supported);
		printk("boot_dump.v1 guest.iommu implementation=topology-only "
			"translation=disabled interrupt_remapping=unsupported\n");
		break;
	}
	case DMAR_RUNTIME_TOPOLOGY_REJECTED:
		printk("boot_dump.v1 guest.iommu implementation=topology-rejected "
			"translation=disabled interrupt_remapping=unsupported\n");
		break;
	case DMAR_RUNTIME_CAPABILITY_REJECTED:
		printk("boot_dump.v1 guest.iommu implementation=capability-rejected "
			"translation=unknown interrupt_remapping=unsupported\n");
		break;
	default:
		printk("boot_dump.v1 guest.iommu implementation=absent "
			"translation=unsupported interrupt_remapping=unsupported\n");
		break;
	}
	printk("  PCI devices\n");
	boot_dump_print_pci();
	printk("boot_dump.v1 guest.end\n");
}
