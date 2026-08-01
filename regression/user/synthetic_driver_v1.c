#include <zero/device_v1/runtime.h>
#include <zero/device_v1/synthetic_driver.h>
#include <zero/device_v1/synthetic_uart.h>
#include <zero/experimental/endpoint_syscall.h>

typedef struct receive_packet {
	zero_experimental_endpoint_receive_descriptor_t descriptor;
	zero_synthetic_driver_v1_message_t message;
} receive_packet_t;

typedef struct send_packet {
	zero_experimental_endpoint_send_descriptor_t descriptor;
	zero_synthetic_driver_v1_message_t message;
} send_packet_t;

static bool message_valid(const zero_synthetic_driver_v1_message_t *message,
		uint64_t generation) {
	return message->magic == ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_MAGIC
		&& message->version == ZERO_SYNTHETIC_DRIVER_V1_VERSION
		&& message->size == sizeof(*message) && message->flags == 0
		&& message->generation == generation;
}

static int64_t receive_message(uint64_t endpoint, receive_packet_t *packet) {
	memset(packet, 0, sizeof(*packet));
	packet->descriptor.size = sizeof(*packet);
	packet->descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	packet->descriptor.flags = ZERO_EXPERIMENTAL_ENDPOINT_OP_WAIT;
	packet->descriptor.deadline_ns = UINT64_MAX;
	packet->descriptor.inline_capacity = sizeof(packet->message);
	packet->descriptor.inline_offset = offsetof(receive_packet_t, message);
	return zero_experimental_endpoint_receive(endpoint, &packet->descriptor);
}

static int64_t send_result(uint64_t endpoint, uint16_t opcode,
		uint64_t generation, uint64_t request_id, int64_t status,
		uint64_t value, uint64_t sequence) {
	send_packet_t packet = {0};
	packet.descriptor.size = sizeof(packet);
	packet.descriptor.version = ZERO_EXPERIMENTAL_ENDPOINT_ABI_EPOCH;
	packet.descriptor.inline_length = sizeof(packet.message);
	packet.descriptor.inline_offset = offsetof(send_packet_t, message);
	packet.message.magic = ZERO_SYNTHETIC_DRIVER_V1_MESSAGE_MAGIC;
	packet.message.version = ZERO_SYNTHETIC_DRIVER_V1_VERSION;
	packet.message.opcode = opcode;
	packet.message.size = sizeof(packet.message);
	packet.message.generation = generation;
	packet.message.request_id = request_id;
	packet.message.payload.result.status = status;
	packet.message.payload.result.value = value;
	packet.message.payload.result.sequence = sequence;
	return zero_experimental_endpoint_send(endpoint, &packet.descriptor);
}

static bool register_request_valid(
		const zero_synthetic_driver_v1_message_t *message) {
	return message->payload.register_access.offset == 0
		&& message->payload.register_access.width == sizeof(uint64_t)
		&& message->payload.register_access.reserved0 == 0
		&& message->payload.register_access.reserved1 == 0;
}

static __attribute__((noreturn)) void driver_exit(uint64_t command_receive,
		uint64_t reply_send, uint64_t synthetic_resource, uint64_t irq_resource,
		uint64_t status) {
	(void)zero_device_irq_mask(irq_resource);
	(void)zero_cap_close(irq_resource);
	(void)zero_cap_close(synthetic_resource);
	(void)zero_cap_close(command_receive);
	(void)zero_cap_close(reply_send);
	process_exit(status);
}

typedef struct uart_context {
	uint64_t resource;
	uint64_t irq;
	uint32_t stage;
	int64_t iir;
	int64_t lsr;
	uint64_t sequence;
	volatile uint8_t expected_byte;
} uart_context_t;

enum uart_probe_stage {
	UART_PROBE_SETUP = 1,
	UART_PROBE_WAIT = 2,
	UART_PROBE_IIR = 3,
	UART_PROBE_LSR = 4,
	UART_PROBE_RBR = 5,
	UART_PROBE_NEUTRALIZE = 6,
	UART_PROBE_ACK = 7,
	UART_PROBE_MASK = 8,
};

static int64_t uart_pio_write(void *opaque, uint64_t offset, uint32_t value) {
	uart_context_t *context = opaque;
	return zero_device_pio_write(context->resource, offset, 1, value);
}

static int64_t uart_pio_read(void *opaque, uint64_t offset) {
	uart_context_t *context = opaque;
	return zero_device_pio_read(context->resource, offset, 1);
}

static int64_t uart_irq_arm(void *opaque) {
	uart_context_t *context = opaque;
	return zero_device_irq_arm(context->irq, 0);
}

static int64_t uart_irq_mask(void *opaque) {
	uart_context_t *context = opaque;
	return zero_device_irq_mask(context->irq);
}

static int64_t uart_loopback(uint64_t resource, uint64_t irq,
		uart_context_t *context) {
	*context = (uart_context_t){.resource = resource, .irq = irq,
		.iir = -SYSCALL_EAGAIN, .lsr = -SYSCALL_EAGAIN};
	const zero_synthetic_uart_v1_ops_t ops = {
		.pio_write = uart_pio_write,
		.pio_read = uart_pio_read,
		.irq_arm = uart_irq_arm,
		.irq_mask = uart_irq_mask,
	};
	context->expected_byte = 1;
	context->stage = UART_PROBE_SETUP;
	int64_t error = zero_synthetic_uart_v1_setup(&ops, context);
	if(error == 0) error = uart_pio_write(context, ZERO_UART_REG_DATA,
		context->expected_byte);
	if(error != 0) return error;
	syscall_device_irq_wait_descriptor_t wait = {
		.size = sizeof(wait), .version = SYSCALL_ABI_VERSION,
		.flags = SYSCALL_DEVICE_IRQ_WAIT_NONBLOCK,
	};
	context->stage = UART_PROBE_WAIT;
	error = -SYSCALL_EAGAIN;
	for(uint32_t poll = 0; poll < 100000 && error == -SYSCALL_EAGAIN; poll++) {
		error = zero_device_irq_wait(irq, &wait);
		if(error == -SYSCALL_EAGAIN)
			(void)zero_syscall6(SYSCALL_THREAD_YIELD, 0, 0, 0, 0, 0, 0);
	}
	if(error == -SYSCALL_EAGAIN) error = -SYSCALL_ETIMEDOUT;
	int64_t value = -SYSCALL_EIO;
	if(error == 0) {
		context->sequence = wait.sequence;
		context->stage = UART_PROBE_IIR;
		context->iir = uart_pio_read(context, ZERO_UART_REG_IIR_FCR);
		context->stage = UART_PROBE_LSR;
		context->lsr = uart_pio_read(context, ZERO_UART_REG_LSR);
		if(context->iir < 0) error = context->iir;
		else if(context->lsr < 0) error = context->lsr;
		else if((context->iir & ZERO_UART_IIR_CAUSE_MASK)
				!= ZERO_UART_IIR_RX_AVAILABLE
				&& (context->iir & ZERO_UART_IIR_CAUSE_MASK)
					!= ZERO_UART_IIR_RX_TIMEOUT)
			error = -SYSCALL_EIO;
		else if(!(context->lsr & ZERO_UART_LSR_DATA_READY))
			error = -SYSCALL_EIO;
	}
	if(error == 0) {
		context->stage = UART_PROBE_RBR;
		error = uart_pio_write(context, ZERO_UART_REG_LCR, ZERO_UART_LCR_8N1);
		if(error == 0) value = uart_pio_read(context, ZERO_UART_REG_DATA);
		if(value < 0) error = value;
		if(error == 0 && (value & 0x0f) != context->expected_byte)
			error = -SYSCALL_EIO;
		if(error == 0) value = context->expected_byte;
	}
	if(error == 0) context->stage = UART_PROBE_NEUTRALIZE;
	int64_t cleanup_error = zero_synthetic_uart_v1_neutralize(&ops, context);
	if(error == 0) error = cleanup_error;
	if(error == 0) {
		context->stage = UART_PROBE_ACK;
		error = zero_device_irq_ack_and_unmask(irq, wait.sequence);
	}
	if(error == 0) context->stage = UART_PROBE_MASK;
	int64_t mask_error = uart_irq_mask(context);
	if(error == 0) error = mask_error;
	return error == 0 ? value : error;
}

__attribute__((noreturn)) void synthetic_driver_v1_main(
		const zero_synthetic_driver_v1_bootstrap_t *bootstrap, size_t size) {
	if(!bootstrap || ((uintptr_t)bootstrap & 7)
			|| size != sizeof(*bootstrap)
			|| bootstrap->magic != ZERO_SYNTHETIC_DRIVER_V1_BOOTSTRAP_MAGIC
			|| bootstrap->version != ZERO_SYNTHETIC_DRIVER_V1_VERSION
			|| bootstrap->flags != 0 || bootstrap->size != sizeof(*bootstrap)
			|| bootstrap->reserved0 != 0 || bootstrap->generation == 0
			|| bootstrap->command_receive == 0 || bootstrap->reply_send == 0
			|| bootstrap->synthetic_resource == 0 || bootstrap->irq_resource == 0
			|| (bootstrap->resource_type != SYSCALL_DEVICE_RESOURCE_PIO
				&& bootstrap->resource_type != SYSCALL_DEVICE_RESOURCE_BUS_CONFIG)
			|| bootstrap->resource_length == 0)
		process_exit(SYSCALL_EINVAL);

	receive_packet_t packet;
	uart_context_t uart = {0};
	int64_t probe = bootstrap->resource_type == SYSCALL_DEVICE_RESOURCE_PIO
		? uart_loopback(bootstrap->synthetic_resource, bootstrap->irq_resource,
			&uart)
		: (int64_t)sizeof(uint64_t);
	uint64_t probe_detail = probe < 0
		? ((uint64_t)uart.stage << 48)
			| ((uint64_t)(uint8_t)uart.iir << 40)
			| ((uint64_t)(uint8_t)uart.lsr << 32)
			| (uart.sequence & UINT32_MAX)
		: (uint64_t)probe;
	int64_t error = send_result(bootstrap->reply_send,
		ZERO_SYNTHETIC_DRIVER_V1_READY, bootstrap->generation, 0,
		probe < 0 ? probe : 0,
		probe_detail, uart.sequence | ((uint64_t)uart.expected_byte << 56));
	if(probe < 0) error = probe;
	if(error != 0)
			driver_exit(bootstrap->command_receive, bootstrap->reply_send,
			bootstrap->synthetic_resource, bootstrap->irq_resource, SYSCALL_EIO);
	for(;;) {
		error = receive_message(bootstrap->command_receive, &packet);
		if(error != 0) driver_exit(bootstrap->command_receive,
			bootstrap->reply_send, bootstrap->synthetic_resource,
			bootstrap->irq_resource,
			(uint64_t)-error);
		if(packet.descriptor.inline_length != sizeof(packet.message)
				|| packet.descriptor.attachment_count != 0
				|| !message_valid(&packet.message, bootstrap->generation)) {
			(void)send_result(bootstrap->reply_send,
				ZERO_SYNTHETIC_DRIVER_V1_ERROR, bootstrap->generation,
				packet.message.request_id, -SYSCALL_EINVAL, 0, 0);
			continue;
		}

		if(packet.message.opcode == ZERO_SYNTHETIC_DRIVER_V1_WRITE_REGISTER
				|| packet.message.opcode
					== ZERO_SYNTHETIC_DRIVER_V1_READ_REGISTER) {
			if(!register_request_valid(&packet.message)) {
				(void)send_result(bootstrap->reply_send,
					ZERO_SYNTHETIC_DRIVER_V1_ERROR, bootstrap->generation,
					packet.message.request_id, -SYSCALL_EINVAL, 0, 0);
				continue;
			}
			syscall_synthetic_device_register_descriptor_t descriptor = {
				.size = sizeof(descriptor),
				.version = SYSCALL_ABI_VERSION,
				.value = packet.message.payload.register_access.value,
			};
			error = packet.message.opcode
					== ZERO_SYNTHETIC_DRIVER_V1_WRITE_REGISTER
				? zero_synthetic_write(bootstrap->synthetic_resource, &descriptor)
				: zero_synthetic_read(bootstrap->synthetic_resource, &descriptor);
			(void)send_result(bootstrap->reply_send,
				error == 0 ? ZERO_SYNTHETIC_DRIVER_V1_RESULT
					: ZERO_SYNTHETIC_DRIVER_V1_ERROR,
				bootstrap->generation, packet.message.request_id, error,
				error == 0 ? descriptor.value : 0,
				error == 0 ? descriptor.notification_sequence : 0);
			continue;
		}

		if(packet.message.opcode
				== ZERO_SYNTHETIC_DRIVER_V1_WAIT_NOTIFICATION) {
			syscall_synthetic_device_wait_descriptor_t descriptor = {
				.size = sizeof(descriptor),
				.version = SYSCALL_ABI_VERSION,
				.deadline_ns = UINT64_MAX,
			};
			error = zero_synthetic_wait(bootstrap->synthetic_resource, &descriptor);
			(void)send_result(bootstrap->reply_send,
				error == 0 ? ZERO_SYNTHETIC_DRIVER_V1_RESULT
					: ZERO_SYNTHETIC_DRIVER_V1_ERROR,
				bootstrap->generation, packet.message.request_id, error, 0,
				error == 0 ? descriptor.notification_sequence : 0);
			continue;
		}

		if(packet.message.opcode
				== ZERO_SYNTHETIC_DRIVER_V1_ACK_NOTIFICATION) {
			uint64_t sequence = packet.message.payload.notification.sequence;
			error = zero_synthetic_ack(bootstrap->synthetic_resource, sequence);
			(void)send_result(bootstrap->reply_send,
				error == 0 ? ZERO_SYNTHETIC_DRIVER_V1_ACK
					: ZERO_SYNTHETIC_DRIVER_V1_ERROR,
				bootstrap->generation, packet.message.request_id, error, 0,
				error == 0 ? sequence : 0);
			continue;
		}

		if(packet.message.opcode == ZERO_SYNTHETIC_DRIVER_V1_EXIT) {
			uint64_t status = packet.message.payload.exit.status;
			(void)send_result(bootstrap->reply_send,
				ZERO_SYNTHETIC_DRIVER_V1_RESULT, bootstrap->generation,
				packet.message.request_id, 0, status, 0);
			driver_exit(bootstrap->command_receive, bootstrap->reply_send,
				bootstrap->synthetic_resource, bootstrap->irq_resource, status);
		}

		(void)send_result(bootstrap->reply_send, ZERO_SYNTHETIC_DRIVER_V1_ERROR,
			bootstrap->generation, packet.message.request_id,
			-SYSCALL_ENOSYS, 0, 0);
	}
}
