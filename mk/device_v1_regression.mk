DEVICE_V1_REGRESSION_KERNEL_SRCS := \
	regression/src/service/device_v1.c \
	regression/src/kernel/device_authority.c \
	regression/src/kernel/device_authority_irq.c \
	regression/src/kernel/device_authority_mmio.c \
	regression/src/kernel/device_authority_pio.c \
	regression/src/kernel/device_v1_regression_hook.c

DEVICE_V1_REGRESSION_USER_SRCS := \
	regression/user/device_v1_regression_runtime.c \
	regression/user/synthetic_manager_v1.c \
	regression/user/synthetic_driver_v1.c \
	regression/user/integration_phase5_synthetic.c

DEVICE_V1_REGRESSION_NASM_SRCS := \
	regression/src/arch/x86_64/bin/synthetic_driver_v1.nasm \
	regression/src/arch/x86_64/bin/ring3_phase5_synthetic.nasm \
	regression/src/arch/x86_64/bin/ring3_synthetic_wait.nasm

DEVICE_V1_REGRESSION_UNITTEST_SRCS := \
	unittests/capability_batch_test.c \
	unittests/kobject_host.c \
	regression/unittests/main.c \
	regression/unittests/device_v1_abi_test.c \
	regression/unittests/device_v1_test.c \
	regression/unittests/synthetic_device_test.c \
	regression/unittests/synthetic_uart_v1_test.c
