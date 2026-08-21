#include <kernel/firmware/relation.h>

int firmware_pci_relation_validate(const firmware_pci_relation_t *relation) {
	if(!relation || relation->provider_id == 0
			|| relation->provider_generation == 0
			|| relation->provider_key == 0
			|| relation->device > 31 || relation->function > 7
			|| relation->state > FIRMWARE_RELATION_STALE)
		return -EINVAL;
	return 0;
}
