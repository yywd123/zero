#include <kernel/device_claim_manifest.h>
#include <kernel/device_claim_profile_backend.h>

#include <utils/memutils.h>

typedef struct parsed_resource {
	zero_experimental_device_view_resource_record_t resource;
	union {
		zero_experimental_device_pio_detail_record_t pio;
		zero_experimental_device_mmio_detail_record_t mmio;
		zero_experimental_device_irq_detail_record_t irq;
	} detail;
	bool has_detail;
} parsed_resource_t;

typedef struct parsed_view {
	zero_experimental_device_summary_record_t summary;
	device_discovery_locator_t locator;
	bool has_locator;
	device_discovery_property_t properties[DEVICE_DISCOVERY_MAX_PROPERTIES];
	parsed_resource_t resources[DEVICE_DISCOVERY_MAX_RESOURCES];
	uint16_t property_count;
	uint16_t resource_count;
} parsed_view_t;

static int append(device_claim_manifest_plan_t *plan, const void *record,
		uint32_t size) {
	if(plan->record_bytes > sizeof(plan->records) - size) return -E2BIG;
	memcpy(plan->records + plan->record_bytes, record, size);
	plan->record_bytes += size;
	return 0;
}

static int parse_view(device_discovery_view_t *view, parsed_view_t *parsed) {
	if(!view || !parsed || !view->open || view->record_bytes == 0) return -EINVAL;
	memset(parsed, 0, sizeof(*parsed));
	uint32_t cursor = 0;
	uint16_t current_resource = UINT16_MAX;
	uint32_t prior_property_namespace = 0;
	uint32_t prior_property_key = 0;
	uint64_t prior_resource_key = 0;
	while(cursor < view->record_bytes) {
		if(view->record_bytes - cursor < sizeof(zero_experimental_device_record_header_t))
			return -EINVAL;
		zero_experimental_device_record_header_t header;
		memcpy(&header, view->records + cursor, sizeof(header));
		if(header.size < sizeof(header) || header.size > UINT32_MAX - 7)
			return -EINVAL;
		uint32_t span = (header.size + 7U) & ~7U;
		if(span > view->record_bytes - cursor) return -EINVAL;
		const void *record = view->records + cursor;
		if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_SUMMARY) {
			if(cursor != 0 || header.flags != ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
					|| header.size != sizeof(parsed->summary)) return -EINVAL;
			memcpy(&parsed->summary, record, sizeof(parsed->summary));
			if(parsed->summary.reserved != 0 || parsed->summary.generation == 0
					|| parsed->summary.topology_generation == 0
					|| parsed->summary.identity.low != view->identity.low
					|| parsed->summary.identity.high != view->identity.high
					|| parsed->summary.generation != view->generation
					|| (parsed->summary.flags & ~ZERO_EXPERIMENTAL_DEVICE_FLAG_MASK)
					|| (parsed->summary.flags
						& (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
							| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE))
						!= (ZERO_EXPERIMENTAL_DEVICE_FLAG_PRESENT
							| ZERO_EXPERIMENTAL_DEVICE_FLAG_CLAIMABLE))
				return -EINVAL;
		} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_LOCATOR) {
			if(parsed->has_locator || cursor != sizeof(parsed->summary)
					|| parsed->property_count != 0 || parsed->resource_count != 0
					|| header.flags != ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
					|| header.size
						!= sizeof(zero_experimental_device_locator_record_t))
				return -EINVAL;
			const zero_experimental_device_locator_record_t *locator = record;
			if(locator->reserved != 0 || locator->reserved2 != 0
					|| locator->pci_reserved != 0) return -EINVAL;
			device_discovery_locator_t parsed_locator = {
				.kind = locator->kind,
				.segment = locator->segment,
				.bus = locator->bus,
				.device = locator->device,
				.function = locator->function,
				.vendor_id = locator->vendor_id,
				.device_id = locator->device_id,
				.revision = locator->revision,
				.class_code = locator->class_code,
				.subclass = locator->subclass,
				.prog_if = locator->prog_if,
				.firmware_hid = locator->firmware_hid,
				.firmware_uid = locator->firmware_uid,
				.firmware_flags = locator->firmware_flags,
			};
			if(locator->kind == ZERO_EXPERIMENTAL_DEVICE_LOCATOR_KIND_PCI_FUNCTION) {
				if(locator->evidence
						!= ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_KERNEL_VERIFIED
						|| locator->segment != 0 || locator->device > 31
						|| locator->function > 7
						|| locator->firmware_hid != 0
						|| locator->firmware_uid != 0
						|| locator->firmware_flags != 0)
					return -EINVAL;
			} else if(locator->kind
					== ZERO_EXPERIMENTAL_DEVICE_LOCATOR_KIND_FIRMWARE_DEVICE) {
				if(locator->evidence
						!= ZERO_EXPERIMENTAL_DEVICE_LOCATOR_EVIDENCE_PROVIDER_ATTESTED
						|| locator->firmware_hid == 0
						|| locator->segment != 0 || locator->bus != 0
						|| locator->device != 0 || locator->function != 0
						|| locator->vendor_id != 0 || locator->device_id != 0
						|| locator->revision != 0 || locator->class_code != 0
						|| locator->subclass != 0 || locator->prog_if != 0
						|| (locator->firmware_flags
							& ~ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_FLAG_UID_DECLARED)
						|| (((locator->firmware_flags
							& ZERO_EXPERIMENTAL_DEVICE_FIRMWARE_FLAG_UID_DECLARED) == 0)
							&& locator->firmware_uid != 0))
					return -EINVAL;
			} else return -EINVAL;
			if(!device_discovery_locator_equal(&parsed_locator, &view->locator))
				return -EINVAL;
			parsed->locator = parsed_locator;
			parsed->has_locator = true;
		} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_DEVICE_PROPERTY) {
			if(parsed->resource_count != 0
					|| parsed->property_count >= DEVICE_DISCOVERY_MAX_PROPERTIES
					|| header.flags != 0 || header.size != 36 || span != 40)
				return -EINVAL;
			const zero_experimental_device_property_u32_record_t *property = record;
			if(property->value_type != ZERO_EXPERIMENTAL_DEVICE_PROPERTY_VALUE_U32
					|| property->value_length != 4 || property->reserved != 0
					|| property->stream_padding != 0)
				return -EINVAL;
			if(parsed->property_count != 0
					&& (property->namespace_id < prior_property_namespace
						|| (property->namespace_id == prior_property_namespace
							&& property->key <= prior_property_key)))
				return -EINVAL;
			prior_property_namespace = property->namespace_id;
			prior_property_key = property->key;
			parsed->properties[parsed->property_count++] = (device_discovery_property_t) {
				.namespace_id = property->namespace_id,
				.key = property->key,
				.value = property->value,
			};
		} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_VIEW_RESOURCE) {
			if(parsed->resource_count >= DEVICE_DISCOVERY_MAX_RESOURCES
					|| header.flags != ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
					|| header.size != sizeof(zero_experimental_device_view_resource_record_t))
				return -EINVAL;
			current_resource = parsed->resource_count++;
			memcpy(&parsed->resources[current_resource].resource, record,
				sizeof(zero_experimental_device_view_resource_record_t));
			zero_experimental_device_view_resource_record_t *resource
				= &parsed->resources[current_resource].resource;
			if(resource->resource_key == 0
					|| (current_resource != 0
						&& resource->resource_key <= prior_resource_key)
					|| resource->resource_flags != 0 || resource->policy_flags != 0
					|| resource->operation_rights == 0
					|| resource->logical_length == 0
					|| resource->minimum_granularity == 0
					|| resource->resource_epoch == 0
					|| resource->owning_identity.low != parsed->summary.identity.low
					|| resource->owning_identity.high != parsed->summary.identity.high
					|| resource->owning_generation != parsed->summary.generation)
				return -EINVAL;
			prior_resource_key = resource->resource_key;
		} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL
				|| header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL
				|| header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL) {
			if(current_resource == UINT16_MAX
					|| parsed->resources[current_resource].has_detail
					|| header.flags != (ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
						| ZERO_EXPERIMENTAL_DEVICE_RECORD_PRIVILEGED_DETAIL))
				return -EINVAL;
			parsed_resource_t *resource = &parsed->resources[current_resource];
			uint64_t key;
			if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL
					&& resource->resource.resource_type
						== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO
					&& header.size == sizeof(resource->detail.pio)) {
				memcpy(&resource->detail.pio, record, sizeof(resource->detail.pio));
				key = resource->detail.pio.resource_key;
			} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL
					&& resource->resource.resource_type
						== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
					&& header.size == sizeof(resource->detail.mmio)) {
				memcpy(&resource->detail.mmio, record, sizeof(resource->detail.mmio));
				key = resource->detail.mmio.resource_key;
			} else if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL
					&& resource->resource.resource_type
						== ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ
					&& header.size == sizeof(resource->detail.irq)) {
				memcpy(&resource->detail.irq, record, sizeof(resource->detail.irq));
				key = resource->detail.irq.resource_key;
			} else return -EINVAL;
			if(key != resource->resource.resource_key) return -EINVAL;
			resource->has_detail = true;
			if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_PIO_DETAIL
					&& (resource->detail.pio.reserved != 0
						|| resource->detail.pio.length
							!= resource->resource.logical_length
						|| resource->detail.pio.width_mask
							!= resource->resource.policy0))
				return -EINVAL;
			if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_MMIO_DETAIL
					&& (resource->detail.mmio.reserved != 0
						|| resource->detail.mmio.length
							!= resource->resource.logical_length
						|| resource->detail.mmio.page_granularity
							!= resource->resource.minimum_granularity
						|| resource->detail.mmio.cache_policy
							!= resource->resource.policy1))
				return -EINVAL;
			if(header.type == ZERO_EXPERIMENTAL_DEVICE_RECORD_IRQ_DETAIL
					&& resource->detail.irq.reserved != 0)
				return -EINVAL;
			current_resource = UINT16_MAX;
		} else return header.flags & ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
			? -ENOTSUP : -EINVAL;
		cursor += span;
	}
	if(parsed->summary.property_count != parsed->property_count
			|| parsed->summary.resource_count != parsed->resource_count
			|| !parsed->has_locator)
		return -EINVAL;
	for(uint16_t i = 0; i < parsed->resource_count; i++)
		if(!parsed->resources[i].has_detail) return -EPERM;
	return 0;
}

static int install_compare(const device_claim_manifest_install_t *a,
		const device_claim_manifest_install_t *b) {
	return a->tag < b->tag ? -1 : a->tag > b->tag ? 1 : 0;
}

int device_claim_manifest_build(device_discovery_view_t *view,
		const device_claim_profile_snapshot_t *profile,
		const zero_experimental_device_identity_t *proposal_identity,
		const zero_experimental_device_identity_t *manifest_identity,
		uint64_t target_process_identity, uint64_t expiry_ns,
		device_claim_manifest_plan_t *out_plan) {
	if(!view || !profile || !proposal_identity || !manifest_identity || !out_plan
			|| target_process_identity == 0 || expiry_ns == 0)
		return -EINVAL;
	int ret = device_discovery_view_revalidate(view);
	if(ret != 0) return ret;
	parsed_view_t parsed;
	ret = parse_view(view, &parsed);
	if(ret != 0) return ret;
	if(parsed.summary.topology_generation != view->topology_generation)
		return -EINVAL;
	ret = device_discovery_snapshot_revalidate(view->domain, &parsed.locator,
		parsed.summary.generation, view->incarnation,
		parsed.summary.topology_generation, &view->private_binding);
	if(ret != 0) return ret;
	device_discovery_publication_t publication = {
		.identity = parsed.summary.identity,
		.locator = parsed.locator,
		.class_identity = parsed.summary.class_identity,
		.generation = parsed.summary.generation,
		.topology_generation = parsed.summary.topology_generation,
		.flags = parsed.summary.flags,
		.resource_count = parsed.resource_count,
		.property_count = parsed.property_count,
		.private_binding = view->private_binding,
	};
	for(uint16_t i = 0; i < parsed.property_count; i++)
		publication.properties[i] = parsed.properties[i];
	for(uint16_t i = 0; i < parsed.resource_count; i++) {
		parsed_resource_t *source = &parsed.resources[i];
		device_discovery_resource_t *resource = &publication.resources[i];
		*resource = (device_discovery_resource_t) {
			.key = source->resource.resource_key,
			.length = source->resource.logical_length,
			.operation_rights = source->resource.operation_rights,
			.minimum_granularity = source->resource.minimum_granularity,
			.resource_epoch = source->resource.resource_epoch,
			.policy0 = source->resource.policy0,
			.policy1 = source->resource.policy1,
			.type = source->resource.resource_type,
			.flags = source->resource.resource_flags,
			.policy_flags = source->resource.policy_flags,
		};
		if(resource->type == DEVICE_DISCOVERY_RESOURCE_PIO) {
			resource->detail.pio.base = source->detail.pio.base;
			resource->detail.pio.length = source->detail.pio.length;
			resource->detail.pio.width_mask = source->detail.pio.width_mask;
		} else if(resource->type == DEVICE_DISCOVERY_RESOURCE_MMIO) {
			resource->detail.mmio.physical_base
				= source->detail.mmio.physical_base;
			resource->detail.mmio.length = source->detail.mmio.length;
			resource->detail.mmio.page_granularity
				= source->detail.mmio.page_granularity;
			resource->detail.mmio.cache_policy
				= source->detail.mmio.cache_policy;
		} else {
			resource->detail.irq.route_kind = source->detail.irq.route_kind;
			resource->detail.irq.source = source->detail.irq.source;
			resource->detail.irq.trigger = source->detail.irq.trigger;
			resource->detail.irq.polarity = source->detail.irq.polarity;
		}
	}
	device_claim_backend_kind_t backend_kind;
	ret = device_claim_profile_select(&publication, &backend_kind);
	if(ret != 0) return ret;
	if(profile->resource_count != parsed.resource_count) return -ENOTSUP;
	memset(out_plan, 0, sizeof(*out_plan));
	out_plan->backend_kind = backend_kind;
	out_plan->device_identity = parsed.summary.identity;
	out_plan->device_locator = parsed.locator;
	out_plan->device_incarnation = view->incarnation;
	out_plan->class_identity = parsed.summary.class_identity;
	out_plan->device_generation = parsed.summary.generation;
	out_plan->topology_generation = parsed.summary.topology_generation;
	out_plan->private_binding = view->private_binding;
	out_plan->resource_count = parsed.resource_count;
	out_plan->install_count = 2 + parsed.resource_count;
	out_plan->risk_count = (parsed.summary.flags
		& ZERO_EXPERIMENTAL_DEVICE_FLAG_TRUSTED_UNISOLATED) ? 1 : 0;
	zero_experimental_device_proposal_summary_record_t summary = {
		.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_SUMMARY,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(summary) },
		.request_identity = profile->request_identity,
		.proposal_identity = *proposal_identity,
		.manifest_identity = *manifest_identity,
		.target_process_identity = target_process_identity,
		.expiry_ns = expiry_ns,
		.topology_generation = parsed.summary.topology_generation,
		.group_member_count = 1,
		.resource_count = parsed.resource_count,
		.output_install_count = out_plan->install_count,
		.risk_record_count = out_plan->risk_count,
		.total_record_count = 2 + parsed.resource_count * 2
			+ out_plan->risk_count + out_plan->install_count,
	};
	ret = append(out_plan, &summary, sizeof(summary));
	zero_experimental_device_proposal_group_member_record_t member = {
		.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_GROUP_MEMBER,
			.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
			.size = sizeof(member) },
		.device_identity = parsed.summary.identity,
		.device_generation = parsed.summary.generation,
		.expansion_reason_mask = ZERO_EXPERIMENTAL_DEVICE_EXPANSION_REQUESTED,
		.group_generation = (view->private_binding.flags
			& DEVICE_DISCOVERY_PRIVATE_VERIFIED_SINGLETON)
			? view->private_binding.group_generation
			: parsed.summary.topology_generation,
	};
	if(ret == 0) ret = append(out_plan, &member, sizeof(member));
	out_plan->member = member;
	for(uint16_t i = 0; ret == 0 && i < profile->resource_count; i++) {
		const zero_experimental_device_profile_resource_request_record_t *request
			= &profile->resources[i];
		parsed_resource_t *source = NULL;
		for(uint16_t j = 0; j < parsed.resource_count; j++)
			if(parsed.resources[j].resource.resource_key
					== request->view_resource_key) source = &parsed.resources[j];
		if(!source || source->resource.resource_type
				!= request->expected_resource_type
				|| (request->requested_operation_rights
					& ~source->resource.operation_rights)
				|| request->requested_length > source->resource.logical_length
				|| request->requested_offset
					> source->resource.logical_length - request->requested_length)
			return -EINVAL;
		if(request->expected_resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO
				&& (request->type_request_word0 & ~source->resource.policy0))
			return -ENOTSUP;
		if(request->expected_resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
				&& (request->type_request_word0
						!= source->resource.minimum_granularity
					|| request->type_request_word1 != source->resource.policy1
					|| request->requested_offset
						% source->resource.minimum_granularity != 0
					|| request->requested_length
						% source->resource.minimum_granularity != 0))
			return -ENOTSUP;
		if(request->expected_resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ
				&& request->type_request_word0 != source->resource.policy0)
			return -ENOTSUP;
		zero_experimental_device_proposal_resource_record_t resource = {
			.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_RESOURCE,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(resource) },
			.resource_key = i + 1,
			.owning_identity = parsed.summary.identity,
			.owning_generation = parsed.summary.generation,
			.resource_epoch = source->resource.resource_epoch,
			.resource_type = request->expected_resource_type,
			.requirement = ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED,
			.granted_operation_rights = request->requested_operation_rights,
			.granted_offset = request->requested_offset,
			.granted_length = request->requested_length,
			.granted_policy_word0 = request->type_request_word0,
			.granted_policy_word1 = request->type_request_word1,
		};
		ret = append(out_plan, &resource, sizeof(resource));
		out_plan->resources[i].view_resource_key = request->view_resource_key;
		out_plan->resources[i].output_install_tag = request->output_install_tag;
		out_plan->resources[i].resource = resource;
		if(ret != 0) break;
		if(resource.resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO) {
			zero_experimental_device_pio_detail_record_t detail = source->detail.pio;
			detail.header.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_PIO_DETAIL;
			detail.header.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL;
			detail.resource_key = resource.resource_key;
			detail.base += request->requested_offset;
			detail.length = request->requested_length;
			detail.width_mask = (uint32_t)request->type_request_word0;
			out_plan->resources[i].detail.pio = detail;
			ret = append(out_plan, &detail, sizeof(detail));
		} else if(resource.resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO) {
			zero_experimental_device_mmio_detail_record_t detail = source->detail.mmio;
			detail.header.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_MMIO_DETAIL;
			detail.header.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL;
			detail.resource_key = resource.resource_key;
			if(detail.physical_base > UINT64_MAX - request->requested_offset)
				return -EINVAL;
			detail.physical_base += request->requested_offset;
			detail.length = request->requested_length;
			out_plan->resources[i].detail.mmio = detail;
			ret = append(out_plan, &detail, sizeof(detail));
		} else {
			if(request->requested_offset != 0 || request->requested_length != 1)
				return -EINVAL;
			zero_experimental_device_irq_detail_record_t detail = source->detail.irq;
			detail.header.type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_IRQ_DETAIL;
			detail.header.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL;
			detail.resource_key = resource.resource_key;
			out_plan->resources[i].detail.irq = detail;
			ret = append(out_plan, &detail, sizeof(detail));
		}
		out_plan->installs[2 + i] = (device_claim_manifest_install_t) {
			.tag = request->output_install_tag,
			.resource_key = resource.resource_key,
			.rights = request->requested_operation_rights,
			.table = ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER,
			.object_kind = resource.resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO
				? ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_PIO
				: resource.resource_type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
					? ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_MMIO
					: ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_IRQ,
		};
	}
	if(ret != 0) return ret;
	if(out_plan->risk_count) {
		zero_experimental_device_proposal_risk_record_t risk = {
			.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_RISK,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(risk) },
			.risk_kind = ZERO_EXPERIMENTAL_DEVICE_RISK_TRUSTED_UNISOLATED,
			.affected_identity = parsed.summary.identity,
		};
		ret = append(out_plan, &risk, sizeof(risk));
	}
	out_plan->installs[0] = (device_claim_manifest_install_t) {
		.tag = profile->manager_control_install_tag,
		.rights = ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_READ_STATE
			| ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_REVOKE
			| ZERO_EXPERIMENTAL_DEVICE_CONTROL_RIGHT_WAIT_STATE,
		.table = ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_MANAGER,
		.object_kind = ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_CLAIM_CONTROL,
	};
	out_plan->installs[1] = (device_claim_manifest_install_t) {
		.tag = profile->target_bundle_install_tag,
		.rights = ZERO_EXPERIMENTAL_DEVICE_BUNDLE_RIGHT_DESCRIBE,
		.table = ZERO_EXPERIMENTAL_DEVICE_INSTALL_TABLE_OWNER,
		.object_kind = ZERO_EXPERIMENTAL_DEVICE_INSTALL_OBJECT_RESOURCE_BUNDLE,
	};
	for(uint16_t i = 1; i < out_plan->install_count; i++) {
		device_claim_manifest_install_t value = out_plan->installs[i];
		uint16_t j = i;
		while(j != 0 && install_compare(&value, &out_plan->installs[j - 1]) < 0) {
			out_plan->installs[j] = out_plan->installs[j - 1];
			j--;
		}
		out_plan->installs[j] = value;
	}
	for(uint16_t i = 0; ret == 0 && i < out_plan->install_count; i++) {
		device_claim_manifest_install_t *source = &out_plan->installs[i];
		zero_experimental_device_proposal_install_record_t install = {
			.header = { .type = ZERO_EXPERIMENTAL_DEVICE_RECORD_PROPOSAL_INSTALL,
				.flags = ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL,
				.size = sizeof(install) },
			.install_tag = source->tag,
			.resource_key = source->resource_key,
			.target_table = source->table,
			.object_kind = source->object_kind,
			.operation_rights = source->rights,
		};
		ret = append(out_plan, &install, sizeof(install));
	}
	return ret;
}
