#include <kernel/device_claim_profile.h>

#include <utils/memutils.h>

static bool identity_valid(
		const zero_experimental_device_identity_t *identity) {
	return identity->low != 0 || identity->high != 0;
}

static bool resource_type_valid(uint16_t type) {
	return type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO
		|| type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO
		|| type == ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ;
}

static uint64_t resource_rights_mask(uint16_t type) {
	switch(type) {
		case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO:
			return ZERO_EXPERIMENTAL_DEVICE_PIO_RIGHT_MASK;
		case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO:
			return ZERO_EXPERIMENTAL_DEVICE_MMIO_RIGHT_MAP;
		case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ:
			return ZERO_EXPERIMENTAL_DEVICE_IRQ_RIGHT_MASK;
		default:
			return 0;
	}
}

static bool tag_seen(const device_claim_profile_snapshot_t *profile,
		uint16_t count, uint64_t tag) {
	if(profile->manager_control_install_tag == tag
			|| profile->target_bundle_install_tag == tag)
		return true;
	for(uint16_t i = 0; i < count; i++)
		if(profile->resources[i].output_install_tag == tag) return true;
	return false;
}

int device_claim_profile_parse(const void *records, uint32_t bytes,
		device_claim_profile_snapshot_t *out_profile) {
	if(!records || !out_profile || ((uintptr_t)records & 7)) return -EINVAL;
	if(bytes > DEVICE_CLAIM_PROFILE_MAX_BYTES) return -E2BIG;
	if(bytes < sizeof(zero_experimental_device_profile_header_record_t)
			|| (bytes & 7))
		return -EINVAL;
	memset(out_profile, 0, sizeof(*out_profile));
	out_profile->canonical_bytes = bytes;
	memcpy(out_profile->canonical, records, bytes);
	const uint8_t *snapshot = out_profile->canonical;
	zero_experimental_device_profile_header_record_t header;
	memcpy(&header, snapshot, sizeof(header));
	if(header.header.type != ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_HEADER)
		return -ENOTSUP;
	if(header.header.flags != ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
			|| header.header.size != sizeof(header)
			|| !identity_valid(&header.request_identity)
			|| header.profile_flags != 0 || header.reserved0 != 0
			|| header.manager_control_install_tag == 0
			|| header.target_bundle_install_tag == 0
			|| header.manager_control_install_tag
				== header.target_bundle_install_tag
			|| header.reserved1[0] != 0 || header.reserved1[1] != 0)
		return -EINVAL;
	if(header.resource_request_count == 0
			|| header.resource_request_count > DEVICE_CLAIM_PROFILE_MAX_RESOURCES)
		return -EINVAL;
	uint32_t expected_bytes = sizeof(header)
		+ header.resource_request_count
			* sizeof(zero_experimental_device_profile_resource_request_record_t);
	if(bytes != expected_bytes) return -EINVAL;
	out_profile->request_identity = header.request_identity;
	out_profile->manager_control_install_tag
		= header.manager_control_install_tag;
	out_profile->target_bundle_install_tag = header.target_bundle_install_tag;
	out_profile->resource_count = header.resource_request_count;
	const uint8_t *cursor = snapshot + sizeof(header);
	for(uint16_t i = 0; i < header.resource_request_count; i++) {
		zero_experimental_device_profile_resource_request_record_t request;
		memcpy(&request, cursor, sizeof(request));
		if(request.header.type
				!= ZERO_EXPERIMENTAL_DEVICE_RECORD_PROFILE_RESOURCE_REQUEST)
			return -ENOTSUP;
		if(request.header.flags != ZERO_EXPERIMENTAL_DEVICE_RECORD_CRITICAL
				|| request.header.size != sizeof(request)
				|| request.view_resource_key == 0
				|| request.request_flags != 0
				|| request.requested_operation_rights == 0
				|| request.requested_length == 0
				|| request.requested_offset > UINT64_MAX - request.requested_length
				|| request.output_install_tag == 0 || request.reserved != 0)
			return -EINVAL;
		if(!resource_type_valid(request.expected_resource_type)) return -ENOTSUP;
		if(request.requirement == ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_OPTIONAL)
			return -ENOTSUP;
		if(request.requirement != ZERO_EXPERIMENTAL_DEVICE_REQUIREMENT_REQUIRED)
			return -ENOTSUP;
		uint64_t mask = resource_rights_mask(request.expected_resource_type);
		if(request.requested_operation_rights & ~mask) return -ENOTSUP;
		switch(request.expected_resource_type) {
			case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_PIO:
				if(request.type_request_word0 == 0
						|| (request.type_request_word0
							& ~ZERO_EXPERIMENTAL_DEVICE_PIO_WIDTH_MASK)
						|| request.type_request_word1 != 0)
					return -ENOTSUP;
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_MMIO:
				if(request.type_request_word0 == 0
						|| (request.type_request_word0 & 4095)
						|| request.type_request_word1
							!= ZERO_EXPERIMENTAL_DEVICE_MMIO_CACHE_UC)
					return -ENOTSUP;
				break;
			case ZERO_EXPERIMENTAL_DEVICE_RESOURCE_IRQ:
				if((request.type_request_word0
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_LEVEL_SERVICE
						&& request.type_request_word0
							!= ZERO_EXPERIMENTAL_DEVICE_IRQ_POLICY_EDGE_COUNT)
						|| request.type_request_word1 != 0)
					return -ENOTSUP;
				break;
		}
		if(i != 0 && out_profile->resources[i - 1].view_resource_key
				>= request.view_resource_key)
			return -EINVAL;
		if(tag_seen(out_profile, i, request.output_install_tag)) return -EINVAL;
		out_profile->resources[i] = request;
		cursor += sizeof(request);
	}
	return 0;
}
