#include <kernel/resource_grant_pio.h>

#include <kernel/capability.h>
#include <kernel/io.h>
#include <kernel/resource_grant.h>
#include <kernel/resource_grant_object.h>

#include <zero/experimental/resource_grant.h>

#ifdef ZERO_HOST_TEST
#include <kernel/device_test_backend.h>
#endif

bool resource_grant_pio_segment_ok(uint16_t base, uint64_t length,
		uint64_t offset, uint32_t width, uint16_t *out_port) {
	if(width != 1 && width != 2 && width != 4) return false;
	if(offset > length || width > length - offset) return false;
	if(offset > UINT16_MAX - (uint64_t)base) return false;
	if(out_port) *out_port = (uint16_t)(base + offset);
	return true;
}

int resource_grant_pio_resolve(process_t *process, uint64_t handle,
		uint64_t need_right, uint32_t *out_slot, uint16_t *out_base,
		uint64_t *out_length) {
	kobject_t *base = NULL;
	/* cap 层只验证"持有"，grant 自己的读/写权在下面按引擎记录判定。 */
	int ret = capability_lookup(&process->capabilities, (cap_handle_t)handle,
		KOBJECT_TYPE_RESOURCE_GRANT, CAP_RIGHT_CLOSE, &base);
	if(ret != 0) return ret;
	/* 句柄指向的对象里记着 slot 与代际；这里只认规则引擎里的当前状态。 */
	resource_grant_object_t *grant = container_of(base,
		resource_grant_object_t, object);
	uint32_t slot = grant->slot;
	uint64_t generation = grant->generation;
	uint16_t kind = 0;
	uint64_t grant_base = 0, grant_length = 0, rights = 0;
	ret = -EKEYREVOKED;
	if(resource_grant_generation_valid(slot, generation)
			&& resource_grant_describe(slot, &kind, &grant_base, &grant_length,
				&rights, NULL, NULL) == 0
			&& kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO
			&& (rights & need_right) == need_right
			&& grant_base <= UINT16_MAX) {
		if(out_slot) *out_slot = slot;
		if(out_base) *out_base = (uint16_t)grant_base;
		if(out_length) *out_length = grant_length;
		ret = 0;
	}
	kobject_put(base);
	return ret;
}

static int64_t pio_operation(process_t *process, uint64_t handle,
		uint64_t need_right, uint64_t offset, uint32_t width, bool write,
		uint32_t value) {
	uint32_t slot = 0;
	uint16_t base = 0;
	uint64_t length = 0;
	int ret = resource_grant_pio_resolve(process, handle, need_right, &slot,
		&base, &length);
	uint16_t port = 0;
	if(ret != 0) return ret;
	if(!resource_grant_pio_segment_ok(base, length, offset, width, &port))
		return -ERANGE;
	/* 操作期间记一次占用：撤销会因为后置条件不成立而失败。 */
	if(resource_grant_lease(slot) != 0) return -EKEYREVOKED;
	uint32_t read_value = 0;
#ifdef ZERO_HOST_TEST
	const device_test_backend_t *backend = device_test_backend_get();
	if(write)
		ret = backend->pio_write ? backend->pio_write(port, width, value)
			: -ENOTSUP;
	else
		ret = backend->pio_read ? backend->pio_read(port, width, &read_value)
			: -ENOTSUP;
#else
	if(write) {
		if(width == 1) io_write8(port, (uint8_t)value);
		else if(width == 2) io_write16(port, (uint16_t)value);
		else io_write32(port, value);
	} else {
		read_value = width == 1 ? io_read8(port)
			: width == 2 ? io_read16(port) : io_read32(port);
	}
#endif
	(void)resource_grant_unlease(slot);
	if(ret != 0) return ret;
	return write ? 0 : (int64_t)read_value;
}

int64_t resource_grant_pio_read(process_t *process, uint64_t handle,
		uint64_t offset, uint32_t width) {
	if(!process) return -EINVAL;
	return pio_operation(process, handle,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_READ, offset, width, false, 0);
}

int64_t resource_grant_pio_write(process_t *process, uint64_t handle,
		uint64_t offset, uint32_t width, uint32_t value) {
	if(!process) return -EINVAL;
	if(width < 4 && width != 0 && value >= (UINT32_C(1) << (width * 8)))
		return -ERANGE;
	return pio_operation(process, handle,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_WRITE, offset, width, true,
		value);
}
