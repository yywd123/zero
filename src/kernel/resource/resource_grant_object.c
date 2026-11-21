#include <kernel/resource_grant_object.h>
#include <kernel/resource_grant_mmio.h>

#include <kernel/capability.h>
#include <kernel/clocksource.h>
#include <kernel/device_irq_route.h>
#include <kernel/external_vector.h>
#include <kernel/resource_grant_irq.h>
#include <kernel/sched.h>
#include <kernel/syscall_descriptor.h>
#include <kernel/resource_grant.h>
#include <kernel/user_copy.h>
#include <kernel/wait_operation.h>
#include <mm/kmalloc.h>
#include <utils/lock.h>

#include <zero/experimental/resource_grant.h>
/* ACK 的 REARM/KEEP_MASKED 位沿用 Device 区的既有定义，不另造一份。 */
#include <zero/experimental/device.h>

#define RESOURCE_GRANT_CAP_RIGHTS_MASK (ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK \
	| ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MASK \
	| ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK \
	| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_CLOSE)

static raw_spinlock_t grant_lock;

/* 定义在 IRQ 部分：把 handler 注册/注销接进状态机（CREATE 时用）。 */
static void grant_irq_route_ensure(void);

static void grant_publish_noop(void *context) {
	(void)context;
}

static void grant_object_release(kobject_t *object) {
	resource_grant_object_t *grant = container_of(object, resource_grant_object_t,
		object);
	/*
	 * 关闭 cap 与撤销授权是两件事：这里只尝试按后置条件收尾。
	 * 若仍有 lease 未清，范围保持 ACTIVE 且再没有句柄能撤它——记一次 orphan，
	 * 由 resource_grant_orphan_count() 暴露，不让"顺序写错"消失。
	 */
	raw_spinlock_acquire(&grant_lock);
	resource_grant_release_or_orphan(grant->slot);
	raw_spinlock_release(&grant_lock);
	kfree(grant);
}

int resource_grant_object_create(uint32_t slot, uint64_t generation,
		resource_grant_object_t **out_grant) {
	if(!out_grant) return -EINVAL;
	resource_grant_object_t *grant = kmalloc(sizeof(*grant), 0);
	if(!grant) return -ENOMEM;
	kobject_init(&grant->object, KOBJECT_TYPE_RESOURCE_GRANT,
		grant_object_release);
	grant->slot = slot;
	grant->reserved = 0;
	grant->generation = generation;
	*out_grant = grant;
	return 0;
}

static int install_grant(process_t *process, resource_grant_object_t *grant,
		uint64_t rights, cap_handle_t *out_handle) {
	capability_publication_transaction_t publication;
	cap_handle_t installs[CAP_PUBLICATION_MAX_INSTALLS];
	cap_handle_t futures[CAP_PUBLICATION_MAX_RESERVATIONS];
	capability_publication_init(&publication);
	int ret = capability_publication_add_install(&publication,
		&process->capabilities, &grant->object, rights, 0);
	if(ret == 0)
		ret = capability_publication_prepare(&publication, installs, futures);
	if(ret == 0)
		ret = capability_publication_commit(&publication, grant_publish_noop,
			NULL);
	if(ret != 0) {
		capability_publication_abort(&publication, ret < 0 ? ret : -EIO);
		return ret;
	}
	*out_handle = installs[0];
	return 0;
}

/* 取一个 grant 句柄并把它的 slot/generation 与规则引擎对齐。 */
static int lookup_grant(process_t *process, cap_handle_t handle,
		uint64_t required_rights, resource_grant_object_t **out_grant) {
	kobject_t *base = NULL;
	int ret = capability_lookup(&process->capabilities, handle,
		KOBJECT_TYPE_RESOURCE_GRANT, required_rights, &base);
	if(ret != 0) return ret;
	resource_grant_object_t *grant = container_of(base,
		resource_grant_object_t, object);
	/* slot 复用防护：generation 不是当前代际就当作已失效。 */
	if(!resource_grant_generation_valid(grant->slot, grant->generation)) {
		kobject_put(base);
		return -EKEYREVOKED;
	}
	*out_grant = grant;
	return 0;
}

int64_t resource_grant_root_open_syscall(process_t *process, uint64_t kind) {
	if(!process) return -EINVAL;
	/* 只有 kernel 认识的 production root 能取得根空间。 */
	if(!process->production_init_root) return -EPERM;
	if(kind != ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO
			&& kind != ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO
			&& kind != ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ)
		return -EINVAL;
	uint64_t base = 0, length = 0, rights = 0;
	if(kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO) {
		base = 0;
		length = 0x10000ULL;
		rights = ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK;
	} else if(kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ) {
		base = 0;
		length = RESOURCE_GRANT_ISA_IRQ_LIMIT;
		rights = ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK;
	} else {
		/* MMIO 根覆盖物理地址空间；派生时再按 RAM/内核映射做排除，这里只建立空间。 */
		base = 0;
		length = 0x100000000ULL;
		rights = ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MASK;
	}
	raw_spinlock_acquire(&grant_lock);
	uint32_t slot = RESOURCE_GRANT_CAPACITY;
	int ret = resource_grant_root_create((uint16_t)kind, base, length,
		rights | ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_CLOSE, &slot);
	uint64_t generation = 0;
	if(ret == 0)
		ret = resource_grant_describe(slot, NULL, NULL, NULL, NULL, NULL,
			&generation);
	resource_grant_object_t *grant = NULL;
	if(ret == 0) ret = resource_grant_object_create(slot, generation, &grant);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0) ret = install_grant(process, grant,
		CAP_RIGHT_CLOSE, &handle);
	if(grant) kobject_put(&grant->object);
	raw_spinlock_release(&grant_lock);
	return ret == 0 ? (int64_t)handle : ret;
}

int64_t resource_grant_create_syscall(process_t *process, uint64_t space_handle,
		uintptr_t user_request) {
	if(!process || user_request == 0 || (user_request & 7)) return -EINVAL;
	zero_experimental_resource_grant_create_request_t request;
	/* 走统一 descriptor 规则：允许已知前缀的更大结构，超长/错 epoch 分别拒绝。 */
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(request.flags != 0 || request.reserved0 != 0 || request.reserved1 != 0)
		return -EINVAL;
	grant_irq_route_ensure();
	raw_spinlock_acquire(&grant_lock);
	resource_grant_object_t *space = NULL;
	ret = lookup_grant(process, (cap_handle_t)space_handle,
		CAP_RIGHT_CLOSE, &space);
	uint32_t slot = RESOURCE_GRANT_CAPACITY;
	if(ret == 0)
		ret = resource_grant_create(space->slot, request.base, request.length,
			request.rights, &slot);
	uint64_t generation = 0;
	if(ret == 0)
		ret = resource_grant_describe(slot, NULL, NULL, NULL, NULL, NULL,
			&generation);
	/*
	 * IRQ leaf：立刻把向量与平台路由定下来。用不带 typed 的 route，原样保留
	 * MADT 覆写后的 LEVEL/ACTIVE_LOW 位——typed 版本会按调用者的值重写它们。
	 * trigger/polarity 因此不进入 grant 记录（见契约：少一个可写的坏值）。
	 */
	uint8_t vector = 0;
	if(ret == 0 && request.kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ) {
		if(request.base > UINT8_MAX || request.length != 1) ret = -EINVAL;
		uintptr_t ctrl = 0;
		uint32_t gsi = 0;
		if(ret == 0) ret = device_irq_route_isa((uint8_t)request.base, &ctrl, &gsi);
		if(ret == 0 && resource_grant_irq_gsi_in_use(gsi)) ret = -EBUSY;
		if(ret == 0) ret = external_vector_allocate(&vector);
		/* attach 里顺手把 handler 注册到该向量（A2-c2 缺的那一步）。 */
		if(ret == 0)
			ret = resource_grant_irq_attach(slot, generation, gsi, vector,
				ctrl);
		if(ret != 0) {
			if(vector) (void)external_vector_retire(vector);
			(void)resource_grant_release(slot);
			slot = RESOURCE_GRANT_CAPACITY;
		}
	}
	resource_grant_object_t *grant = NULL;
	if(ret == 0) ret = resource_grant_object_create(slot, generation, &grant);
	cap_handle_t handle = CAP_HANDLE_INVALID;
	if(ret == 0)
		ret = install_grant(process, grant, CAP_RIGHT_CLOSE, &handle);
	if(grant) kobject_put(&grant->object);
	if(space) kobject_put(&space->object);
	raw_spinlock_release(&grant_lock);
	return ret == 0 ? (int64_t)handle : ret;
}

int64_t resource_grant_describe_syscall(process_t *process, uint64_t grant_handle,
		uintptr_t user_description) {
	if(!process || user_description == 0 || (user_description & 7))
		return -EINVAL;
	/* 输出记录也要协商：调用者先报 size/epoch，内核只写自己认识的那份。 */
	syscall_descriptor_header_t header;
	if(copy_from_user(&header, (const void *)user_description,
			sizeof(header)) != 0)
		return -EFAULT;
	if(header.version != ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH)
		return -EABIEPOCH;
	if(header.size < sizeof(zero_experimental_resource_grant_description_t))
		return -EINVAL;
	raw_spinlock_acquire(&grant_lock);
	resource_grant_object_t *grant = NULL;
	/* capability_lookup 不接受"零权利"，用每个 grant cap 都带的 CLOSE 作持有证明。 */
	int ret = lookup_grant(process, (cap_handle_t)grant_handle,
		CAP_RIGHT_CLOSE, &grant);
	zero_experimental_resource_grant_description_t description = {0};
	if(ret == 0) {
		description.size = sizeof(description);
		description.epoch = ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH;
		ret = resource_grant_describe(grant->slot, &description.kind,
			&description.base, &description.length, &description.rights,
			&description.parent_slot, &description.generation);
	}
	if(ret == 0)
		ret = copy_to_user((void *)user_description, &description,
			sizeof(description));
	if(grant) kobject_put(&grant->object);
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_mmio_map_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request) {
	if(!process || user_request == 0 || (user_request & 7)) return -EINVAL;
	zero_experimental_resource_grant_mmio_map_request_t request;
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_MAP_FIXED_NOREPLACE);
	if(ret != 0) return ret;
	raw_spinlock_acquire(&grant_lock);
	resource_grant_object_t *grant = NULL;
	ret = lookup_grant(process, (cap_handle_t)handle, CAP_RIGHT_CLOSE, &grant);
	uint32_t slot = RESOURCE_GRANT_CAPACITY;
	if(ret == 0) slot = grant->slot;
	if(grant) kobject_put(&grant->object);
	uint16_t kind = 0;
	uint64_t base = 0, length = 0, rights = 0;
	if(ret == 0)
		ret = resource_grant_describe(slot, &kind, &base, &length, &rights,
			NULL, NULL);
	if(ret == 0 && (kind != ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO
			|| !(rights & ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MAP)))
		ret = -EPERM;
	/* 必须落在自己这份 grant 里：这是范围授权，不是"整段 MMIO 可用"。 */
	if(ret == 0 && (request.offset > length
			|| request.length > length - request.offset))
		ret = -ERANGE;
	if(ret == 0)
		ret = resource_grant_mmio_map(process, slot, base, request.offset,
			request.length, (uintptr_t)request.target_virtual_address,
			request.protections, request.flags);
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_mmio_unmap_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request) {
	if(!process || user_request == 0 || (user_request & 7)) return -EINVAL;
	zero_experimental_resource_grant_mmio_unmap_request_t request;
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH, 0);
	if(ret != 0) return ret;
	if(request.reserved0 != 0 || request.reserved1 != 0) return -EINVAL;
	raw_spinlock_acquire(&grant_lock);
	resource_grant_object_t *grant = NULL;
	ret = lookup_grant(process, (cap_handle_t)handle, CAP_RIGHT_CLOSE, &grant);
	uint32_t slot = RESOURCE_GRANT_CAPACITY;
	if(ret == 0) slot = grant->slot;
	if(grant) kobject_put(&grant->object);
	uint16_t kind = 0;
	uint64_t rights = 0;
	if(ret == 0) ret = resource_grant_describe(slot, &kind, NULL, NULL, &rights,
		NULL, NULL);
	if(ret == 0 && (kind != ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO
			|| !(rights & ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_UNMAP)))
		ret = -EPERM;
	if(ret == 0)
		ret = resource_grant_mmio_unmap(process, slot,
			(uintptr_t)request.target_virtual_address, request.length);
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_install_syscall(process_t *process,
		uint64_t process_handle, uint64_t grant_handle) {
	if(!process) return -EINVAL;
	raw_spinlock_acquire(&grant_lock);
	process_t *target = NULL;
	int ret = process_capability_lookup(process, (cap_handle_t)process_handle,
		ZERO_EXPERIMENTAL_CONSTRUCTION_PROCESS_RIGHT_INSTALL_CAPABILITY,
		&target);
	resource_grant_object_t *grant = NULL;
	if(ret == 0)
		ret = lookup_grant(process, (cap_handle_t)grant_handle,
			CAP_RIGHT_CLOSE, &grant);
	cap_handle_t installed = CAP_HANDLE_INVALID;
	if(ret == 0) {
		uint64_t rights = 0;
		uint16_t kind = 0;
		ret = resource_grant_describe(grant->slot, &kind, NULL, NULL, &rights,
			NULL, NULL);
		if(ret == 0)
			ret = install_grant(target, grant,
				CAP_RIGHT_CLOSE,
				&installed);
	}
	if(grant) kobject_put(&grant->object);
	if(target) kobject_put(&target->object);
	raw_spinlock_release(&grant_lock);
	return ret == 0 ? (int64_t)installed : ret;
}


/* ---------------- IRQ：ARM / MASK / ACK（A2-c2 第一半） ---------------- */

static struct intr_regs_frame *grant_irq_dispatch(struct intr_regs_frame *frame,
		void *data) {
	uint32_t slot = (uint32_t)(uintptr_t)data;
	uint64_t sequence = 0;
	(void)resource_grant_irq_deliver(slot, &sequence);
	/*
	 * 进中断就先 mask：电平触发在设备被服务前会持续拉高，不 mask 就是风暴。
	 * ACK(KEEP) 保持 masked，ACK(REARM) 重新 unmask。
	 */
	uint8_t vector = 0;
	uint32_t gsi = 0;
	if(resource_grant_irq_lookup(slot, &gsi, &vector) == 0 && vector)
		(void)device_irq_mask(vector, grant_irq_dispatch, data);
	return frame;
}

/*
 * 路由注册/注销：`device_irq_unmask()` 只接受已注册的 (handler, data)，所以 handler
 * 必须在 ARM 之前挂到这个向量上。数据是 slot 本身（中断路径不带 grant 对象）。
 */
static int grant_irq_route_install(uint32_t slot, uint8_t vector,
		uintptr_t ctrl_data) {
	return device_irq_register_masked(vector, grant_irq_dispatch,
		(void *)(uintptr_t)slot, ctrl_data);
}

static int grant_irq_route_uninstall(uint32_t slot, uint8_t vector) {
	return device_irq_unregister(vector, grant_irq_dispatch,
		(void *)(uintptr_t)slot);
}

static const resource_grant_irq_route_ops_t grant_irq_route_ops = {
	.install = grant_irq_route_install,
	.uninstall = grant_irq_route_uninstall,
};

/* 一次性把路由注册/注销接进 IRQ 状态机；幂等。 */
static void grant_irq_route_ensure(void) {
	static bool ready;
	if(ready) return;
	resource_grant_irq_set_route_ops(&grant_irq_route_ops);
	ready = true;
}

/* 取 kind==IRQ 的 grant slot；顺带给出 vector。 */
static int irq_grant_lookup(process_t *process, uint64_t handle, uint32_t *out_slot,
		uint8_t *out_vector) {
	resource_grant_object_t *grant = NULL;
	int ret = lookup_grant(process, (cap_handle_t)handle, CAP_RIGHT_CLOSE, &grant);
	if(ret != 0) return ret;
	uint32_t slot = grant->slot;
	kobject_put(&grant->object);
	uint32_t gsi = 0;
	uint8_t vector = 0;
	ret = resource_grant_irq_lookup(slot, &gsi, &vector);
	if(ret != 0) return -EKEYREVOKED;
	if(out_slot) *out_slot = slot;
	if(out_vector) *out_vector = vector;
	return 0;
}


int64_t resource_grant_irq_delivery_read_syscall(process_t *process,
		uint64_t handle, uintptr_t user_buffer, uint64_t capacity,
		uint64_t flags) {
	if(!process || user_buffer == 0 || (user_buffer & 7)) return -EINVAL;
	if(flags != 0) return -EINVAL;
	if(capacity < sizeof(zero_experimental_resource_grant_irq_delivery_t))
		return -E2BIG;
	uint32_t slot = 0;
	uint8_t vector = 0;
	raw_spinlock_acquire(&grant_lock);
	int ret = irq_grant_lookup(process, handle, &slot, &vector);
	zero_experimental_resource_grant_irq_delivery_t record = {0};
	if(ret == 0) {
		record.size = sizeof(record);
		record.epoch = ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH;
		ret = resource_grant_irq_delivery_read(slot, &record.sequence,
			&record.gsi, &record.coalesced);
	}
	raw_spinlock_release(&grant_lock);
	if(ret != 0) return ret;
	return copy_to_user((void *)user_buffer, &record, sizeof(record));
}

int64_t resource_grant_irq_arm_syscall(process_t *process, uint64_t handle) {
	if(!process) return -EINVAL;
	uint32_t slot = 0;
	uint8_t vector = 0;
	raw_spinlock_acquire(&grant_lock);
	int ret = irq_grant_lookup(process, handle, &slot, &vector);
	if(ret == 0) ret = resource_grant_irq_arm(slot, 0);
	if(ret == 0) {
		ret = device_irq_unmask(vector, grant_irq_dispatch,
			(void *)(uintptr_t)slot);
		if(ret != 0) (void)resource_grant_irq_mask(slot, 0);
	}
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_irq_mask_syscall(process_t *process, uint64_t handle) {
	if(!process) return -EINVAL;
	uint32_t slot = 0;
	uint8_t vector = 0;
	raw_spinlock_acquire(&grant_lock);
	int ret = irq_grant_lookup(process, handle, &slot, &vector);
	if(ret == 0) {
		ret = resource_grant_irq_mask(slot, 0);
		if(ret == 0 && vector)
			ret = device_irq_mask(vector, grant_irq_dispatch,
				(void *)(uintptr_t)slot);
	}
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_irq_ack_syscall(process_t *process, uint64_t handle,
		uint64_t sequence, uint64_t reserved, uint64_t flags) {
	if(!process || reserved != 0) return -EINVAL;
	bool rearm = false;
	if(flags == ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_REARM) rearm = true;
	else if(flags != ZERO_EXPERIMENTAL_DEVICE_IRQ_ACK_KEEP_MASKED) return -EINVAL;
	uint32_t slot = 0;
	uint8_t vector = 0;
	raw_spinlock_acquire(&grant_lock);
	int ret = irq_grant_lookup(process, handle, &slot, &vector);
	if(ret == 0) {
		/* 序号必须是当前这次投递，否则是在 ACK 别人的中断。 */
		if(sequence != resource_grant_irq_sequence(slot)) ret = -EINVAL;
		else ret = resource_grant_irq_ack(slot, rearm, 0);
	}
	if(ret == 0 && rearm && vector)
		ret = device_irq_unmask(vector, grant_irq_dispatch,
			(void *)(uintptr_t)slot);
	raw_spinlock_release(&grant_lock);
	return ret;
}

/* 结果映射与 claim 时代的 WAIT 一致：撤销/关闭在驱动看来都是"这路 IRQ 没了"。 */
static int grant_irq_wait_result(wait_result_t result) {
	switch(result) {
		case WAIT_RESULT_CONDITION: return 0;
		case WAIT_RESULT_TIMEOUT: return -ETIMEDOUT;
		case WAIT_RESULT_REVOKED:
		case WAIT_RESULT_CLOSED: return -EKEYREVOKED;
		case WAIT_RESULT_CANCELED:
		case WAIT_RESULT_THREAD_DEATH:
		default: return -ECANCELED;
	}
}

/*
 * 一次阻塞等待。
 *
 * 锁序（全文只有这一个顺序）：install_current → grant_lock。调度安装带调度语义，
 * 不能裹在 grant_lock 里；反过来投递路径持 grant_lock 再取 sched_lock 是允许的。
 */
static int grant_irq_wait_once(process_t *process, uint32_t slot,
		uint64_t handle, uint64_t deadline_ns) {
	wait_operation_t *operation = NULL;
	int ret = resource_grant_irq_wait_prepare(process->quota_account,
		deadline_ns, &operation);
	if(ret != 0) return ret;
	/* 关 cap / 撤 cap 也要能唤醒：这条依赖必须在阻塞之前挂好。 */
	ret = resource_grant_irq_wait_bind_cap(operation, process,
		(cap_handle_t)handle);
	if(ret != 0) {
		(void)wait_operation_complete(operation, WAIT_RESULT_CANCELED, 0);
		wait_operation_put(operation);
		return ret;
	}
	ret = sched_wait_operation_install_current(operation);
	if(ret != 0) {
		(void)wait_operation_complete(operation, WAIT_RESULT_CANCELED, 0);
		wait_operation_put(operation);
		return ret;
	}
	raw_spinlock_acquire(&grant_lock);
	ret = resource_grant_irq_wait_attach(slot, operation);
	raw_spinlock_release(&grant_lock);
	if(ret != 0) {
		/* 投递先到（ret==1）也走这里：不阻塞，按"已投递"返回 0。 */
		if(ret == 1)
			(void)wait_operation_complete(operation,
				WAIT_RESULT_CONDITION, 0);
		(void)sched_wait_operation_abandon(operation);
		wait_operation_put(operation);
		return ret == 1 ? 0 : ret;
	}
	if(sched_wait_operation_block_current(operation)) sched_yield();
	int32_t detail = 0;
	wait_result_t result = sched_wait_operation_finish_current(operation,
		&detail);
	ret = grant_irq_wait_result(result);
	sched_wait_operation_frame_complete(operation);
	/* 让同一路 IRQ 立刻可以再等（超时是常态：tick 驱动每 100ms 一次）。 */
	raw_spinlock_acquire(&grant_lock);
	resource_grant_irq_wait_abandon(slot);
	raw_spinlock_release(&grant_lock);
	return ret;
}

int64_t resource_grant_irq_wait_syscall(process_t *process, uint64_t handle,
		uintptr_t user_request) {
	if(!process || user_request == 0) return -EINVAL;
	zero_experimental_resource_grant_irq_wait_request_t request;
	int ret = syscall_descriptor_copy_fixed_version(user_request, &request,
		sizeof(request), ZERO_EXPERIMENTAL_RESOURCE_GRANT_ABI_EPOCH,
		ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_WAIT_NONBLOCK);
	if(ret != 0) return ret;
	if(request.reserved0 != 0) return -EINVAL;
	bool nonblock = (request.flags
		& ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_WAIT_NONBLOCK) != 0;
	/* 非阻塞没有"期限"可言：两者同时出现是调用者写错了。 */
	if(nonblock && request.deadline_ns != 0) return -EINVAL;
	uint64_t deadline_ns = nonblock ? UINT64_MAX : request.deadline_ns;
	uint32_t slot = 0;
	uint8_t vector = 0;
	raw_spinlock_acquire(&grant_lock);
	ret = irq_grant_lookup(process, handle, &slot, &vector);
	raw_spinlock_release(&grant_lock);
	if(ret != 0) return ret;
	for(;;) {
		if(resource_grant_irq_pending(slot)) return 0;
		/* 撤掉的 slot 不能再等：sequence 归零也可能是撤销，用 lookup 复核。 */
		if(resource_grant_irq_lookup(slot, NULL, NULL) != 0)
			return -EKEYREVOKED;
		if(nonblock) return -EAGAIN;
		if(deadline_ns != UINT64_MAX && clocksource_ns() >= deadline_ns)
			return -ETIMEDOUT;
		ret = grant_irq_wait_once(process, slot, handle, deadline_ns);
		if(ret != 0) return ret;
	}
}

int64_t resource_grant_release_syscall(process_t *process, uint64_t grant_handle) {
	if(!process) return -EINVAL;
	raw_spinlock_acquire(&grant_lock);
	resource_grant_object_t *grant = NULL;
	int ret = lookup_grant(process, (cap_handle_t)grant_handle,
		CAP_RIGHT_CLOSE, &grant);
	if(ret == 0) ret = resource_grant_release(grant->slot);
	if(grant) kobject_put(&grant->object);
	raw_spinlock_release(&grant_lock);
	return ret;
}
