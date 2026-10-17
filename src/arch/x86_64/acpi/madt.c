#include <acpi/table.h>

#include <utils/memutils.h>

static bool madt_interrupt_flags_valid(uint16_t flags) {
	uint16_t polarity = flags & ACPI_MADT_POLARITY_MASK;
	uint16_t triggering = flags & ACPI_MADT_TRIGGERING_MASK;
	return (polarity == ACPI_MADT_POLARITY_CONFORMING
			|| polarity == ACPI_MADT_POLARITY_ACTIVE_HIGH
			|| polarity == ACPI_MADT_POLARITY_ACTIVE_LOW)
	&& (triggering == ACPI_MADT_TRIGGERING_CONFORMING
			|| triggering == ACPI_MADT_TRIGGERING_EDGE
			|| triggering == ACPI_MADT_TRIGGERING_LEVEL)
	&& (flags & ~(ACPI_MADT_POLARITY_MASK
			| ACPI_MADT_TRIGGERING_MASK)) == 0;
}

int acpi_madt_for_each(const struct acpi_madt *madt,
		acpi_madt_entry_callback_t callback, void *context) {
	if(!madt || !callback || madt->hdr.length < sizeof(*madt)) return -EINVAL;
	size_t remaining = madt->hdr.length - sizeof(*madt);
	const uint8_t *cursor = (const uint8_t *)madt->entries;
	while(remaining > 0) {
		if(remaining < sizeof(struct acpi_entry_hdr)) return -EINVAL;
		const struct acpi_entry_hdr *entry =
			(const struct acpi_entry_hdr *)cursor;
		if(entry->length < sizeof(*entry) || entry->length > remaining)
			return -EINVAL;

		int ret = callback(entry, context);
		if(ret != 0) return ret;
		cursor += entry->length;
		remaining -= entry->length;
	}
	return 0;
}

static int acpi_interrupt_topology_entry(
		const struct acpi_entry_hdr *entry, void *context) {
	struct acpi_interrupt_topology *topology = context;
	if(entry->type == ACPI_MADT_ENTRY_TYPE_IOAPIC) {
		if(entry->length < sizeof(struct acpi_madt_ioapic)
				|| topology->ioapic_count == ACPI_MAX_IOAPICS)
			return -EINVAL;
		const struct acpi_madt_ioapic *ioapic =
			(const struct acpi_madt_ioapic *)entry;
		if(ioapic->address == 0) return -EINVAL;
		for(size_t i = 0; i < topology->ioapic_count; i++) {
			if(topology->ioapics[i].id == ioapic->id
					|| topology->ioapics[i].address == ioapic->address
					|| topology->ioapics[i].gsi_base == ioapic->gsi_base)
				return -EINVAL;
		}
		topology->ioapics[topology->ioapic_count++] = *ioapic;
		return 0;
	}

	if(entry->type == ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE) {
		if(entry->length < sizeof(
				struct acpi_madt_interrupt_source_override)
				|| topology->override_count == ACPI_MAX_INTERRUPT_OVERRIDES)
			return -EINVAL;
		const struct acpi_madt_interrupt_source_override *override =
			(const struct acpi_madt_interrupt_source_override *)entry;
		/* ACPI defines ISO bus 0 as ISA. Other buses need a bus-specific model. */
		if(override->bus != 0 || !madt_interrupt_flags_valid(override->flags))
			return -EINVAL;
		for(size_t i = 0; i < topology->override_count; i++) {
			if(topology->overrides[i].source == override->source
					|| topology->overrides[i].gsi == override->gsi)
				return -EINVAL;
		}
		topology->overrides[topology->override_count++] = *override;
	}
	return 0;
}

int acpi_madt_parse_interrupt_topology(const struct acpi_madt *madt,
		struct acpi_interrupt_topology *topology) {
	if(!topology) return -EINVAL;
	memset(topology, 0, sizeof(*topology));
	int ret = acpi_madt_for_each(madt, acpi_interrupt_topology_entry,
		topology);
	if(ret != 0 || topology->ioapic_count == 0) return -EINVAL;
	return 0;
}

static int acpi_madt_route_isa_irq_with_defaults(
		const struct acpi_interrupt_topology *topology, uint8_t source,
		uint16_t default_flags, uint32_t *gsi, uint16_t *flags) {
	if(!topology || !gsi || !flags
			|| !madt_interrupt_flags_valid(default_flags))
		return -EINVAL;
	*gsi = source;
	*flags = default_flags;
	for(size_t i = 0; i < topology->override_count; i++) {
		const struct acpi_madt_interrupt_source_override *override =
			&topology->overrides[i];
		if(override->source != source) continue;
		*gsi = override->gsi;
		*flags = override->flags;
		/* ISO conforming attributes inherit the ISA bus defaults. */
		if((*flags & ACPI_MADT_POLARITY_MASK)
				== ACPI_MADT_POLARITY_CONFORMING)
			*flags |= default_flags & ACPI_MADT_POLARITY_MASK;
		if((*flags & ACPI_MADT_TRIGGERING_MASK)
				== ACPI_MADT_TRIGGERING_CONFORMING)
			*flags |= default_flags & ACPI_MADT_TRIGGERING_MASK;
		break;
	}
	return 0;
}

int acpi_madt_route_isa_irq(const struct acpi_interrupt_topology *topology,
		uint8_t source, uint32_t *gsi, uint16_t *flags) {
	return acpi_madt_route_isa_irq_with_defaults(topology, source,
		ACPI_MADT_POLARITY_ACTIVE_HIGH | ACPI_MADT_TRIGGERING_EDGE,
		gsi, flags);
}

int acpi_madt_route_sci_irq(const struct acpi_interrupt_topology *topology,
		uint8_t source, uint32_t *gsi, uint16_t *flags) {
	return acpi_madt_route_isa_irq_with_defaults(topology, source,
		ACPI_MADT_POLARITY_ACTIVE_LOW | ACPI_MADT_TRIGGERING_LEVEL,
		gsi, flags);
}
