#include <zero/device_v1/runtime.h>
#include <zero/device_v1/synthetic_manager.h>

#define CONTROL_VADDR UINT64_C(0x600000)
#define CONTROL_HANDLE UINT64_C(0x100000002)
#define DOMAIN_HANDLE UINT64_C(0x100000001)
#define MANAGER_HANDLE UINT64_C(0x100000003)
#define PROCESS_SELF_HANDLE UINT64_C(0x100000004)
#define WORKSPACE_VADDR UINT64_C(0x700000)
#define WORKSPACE_PAGES 16U

extern const uint8_t integration_synthetic_driver_start[];
extern const uint8_t integration_synthetic_driver_end[];

__attribute__((noreturn)) void integration_phase5_synthetic_main(void) {
	volatile uint64_t *control = (void *)CONTROL_VADDR;
	int64_t memory = zero_memory_create(WORKSPACE_PAGES * ZERO_PAGE_SIZE,
		CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_CLOSE, 0);
	if(memory < 0 || zero_memory_map((uint64_t)memory, WORKSPACE_VADDR,
			MEMORY_PROT_READ | MEMORY_PROT_WRITE) != 0) process_exit(90);
	zero_synthetic_manager_v1_config_t config = {
		.manager = MANAGER_HANDLE, .resource_domain = DOMAIN_HANDLE,
		.manager_process = PROCESS_SELF_HANDLE,
		.child_code_address = UINT64_C(0x400000),
		.child_bootstrap_address = UINT64_C(0x500000),
		.child_stack_address = UINT64_C(0x7fffffdfc000),
		.loader_staging_address = UINT64_C(0x610000),
		.audit_cookie_base = UINT64_C(0x53594e5449001000),
		.device_index = 1,
		.diagnostic_words = control,
		.driver_image = integration_synthetic_driver_start,
		.driver_image_size = integration_synthetic_driver_end
			- integration_synthetic_driver_start,
	};
	int error = zero_synthetic_manager_v1_verify_lifecycle(&config,
		(void *)WORKSPACE_VADDR);
	control[1] = ((zero_synthetic_manager_v1_workspace_t *)WORKSPACE_VADDR)
		->failure_stage;
	control[2] = ((zero_synthetic_manager_v1_workspace_t *)WORKSPACE_VADDR)
		->diagnostic_stage;
	control[0] = error == 0 ? 1 : (uint64_t)(uint32_t)-error;
	process_exit(error == 0 ? 0 : 91);
}
