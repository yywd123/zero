#include <uacpi/kernel_api.h>
#include <uacpi/platform/arch_helpers.h>

#include <acpi/acpi.h>
#include <arch/x86_64/drv/hpet.h>
#include <kernel/clocksource.h>

#include <kernel/io.h>
#include <kernel/cpu.h>
#include <kernel/ioapic.h>
#include <kernel/intr.h>
#include <kernel/paging.h>

#include <mm/vmem.h>
#include <mm/kmalloc.h>
#include <mm/buddy.h>

#include <drv/pci.h>

#include <kernel/log.h>

#include <utils/debug.h>
#include <utils/lock.h>

#include <efi/efi.h>

/*
 * RSDP physical address — found from UEFI config tables
 * before uACPI takes over.
 */
static uacpi_phys_addr g_rsdp_phys;

void acpi_save_rsdp(uacpi_phys_addr phys) {
	g_rsdp_phys = phys;
}

uacpi_status uacpi_kernel_get_rsdp(uacpi_phys_addr *out) {
	if(g_rsdp_phys) {
		*out = g_rsdp_phys;
		return UACPI_STATUS_OK;
	}
	return UACPI_STATUS_NOT_FOUND;
}

/*
 * uACPI 用同一接口映射 table RAM 和 SystemMemory operation region，调用点无法
 * 区分普通内存与设备寄存器。为避免 AML 通过 WB direct map 访问 MMIO，这里保守地
 * 把涉及的 direct-map page 改成 UC；ACPI table page 只在固件解析路径使用。
 */
void *uacpi_kernel_map(uacpi_phys_addr addr, uacpi_size len) {
	if(addr > UINTPTR_MAX
			|| !paging_physical_range_in_direct_map_window(
				(uintptr_t)addr, len))
		return NULL;
	uintptr_t mapped;
	if(paging_direct_map_set_uc((uintptr_t)addr, len, &mapped) != 0) return NULL;
	return (void *)mapped;
}

void uacpi_kernel_unmap(void *addr, uacpi_size len) {
	(void)addr;
	(void)len;
}

/*
 * Logging
 */
void uacpi_kernel_log(uacpi_log_level lvl, const uacpi_char *msg) {
	(void)lvl;
	printk("uacpi: %s", msg);
}

/*
 * Memory allocation
 *
 * Small (<=KMALLOC_MAX_OBJECT_SIZE): slub kmalloc caches
 * Large:       buddy allocator (page-level)
 *
 * Free uses the page_t flags to distinguish pools:
 * PG_SLUB → slub_free, otherwise → buddy_free.
 */

void *uacpi_kernel_alloc(uacpi_size size) {
	if(size <= KMALLOC_MAX_OBJECT_SIZE) {
		slub_cache_t *cache = kmalloc_get_cache((uint16_t)size, 0);
		if(cache) {
			void *ptr = slub_allocate(cache);

			if(ptr) {
				return ptr;
			}
		}
	}

	int order = 0;
	while(order <= BUDDY_MAX_ORDER && (uacpi_size)BUDDY_SIZE(order) < size)
		order++;

	if(order > BUDDY_MAX_ORDER) return 0;

	page_t *page = buddy_alloc(ZONE_NORMAL, order);
	if (!page) return 0;
	assert(page->flags != 0);

	return (void *)vmem_higher_half_from_page(page);
}

void uacpi_kernel_free(void *mem) {
	if(!mem) return;

	page_t *page = vmem_higher_half_to_page(mem);

	if((page->flags & 7) == 7) {
		panic("fault mem=%p\n", mem);
	}

	if(page->flags & PG_SLUB) {
		slub_free(mem);
	} else {
		buddy_free(page);
	}
}

/*
 * Timer
 */
uacpi_u64 uacpi_kernel_get_nanoseconds_since_boot(void) {
	return clocksource_ns();
}

void uacpi_kernel_stall(uacpi_u8 usec) {
	clocksource_busywait((uacpi_u64)usec * TIME_1US);
}

void uacpi_kernel_sleep(uacpi_u64 msec) {
	clocksource_busywait(msec * TIME_1MS);
}

/*
 * Thread / CPU identification
 */
uacpi_thread_id uacpi_kernel_get_thread_id(void) {
	cpu_t volatile *cpu = per_cpu;
	if(cpu && cpu->current_thread)
		return (uacpi_thread_id)(uintptr_t)cpu->current_thread;
	/* boot identity 使用低位 tag，避免与对齐的 thread_t 指针冲突。 */
	return (uacpi_thread_id)(((uintptr_t)cpu) | 1);
}

/*
 * Interrupt flag save / restore
 */
uacpi_interrupt_state uacpi_kernel_disable_interrupts(void) {
	uacpi_interrupt_state state;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(state) :: "memory");
	return state;
}

void uacpi_kernel_restore_interrupts(uacpi_interrupt_state state) {
	if(state & 0x200) __asm__ volatile("sti" ::: "memory");
	else __asm__ volatile("cli" ::: "memory");
}

/*
 * Spinlock
 *
 * uACPI spinlock API requires returning the saved CPU flags.
 */
typedef struct {
	irq_spinlock_t lock;
} uacpi_spinlock;

uacpi_handle uacpi_kernel_create_spinlock(void) {
	uacpi_spinlock *sl = uacpi_kernel_alloc(sizeof(uacpi_spinlock));
	if(!sl) return 0;
	sl->lock.lock = 0;
	return sl;
}

void uacpi_kernel_free_spinlock(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

uacpi_cpu_flags uacpi_kernel_lock_spinlock(uacpi_handle handle) {
	uacpi_spinlock *sl = handle;
	return irq_spinlock_acquire(&sl->lock);
}

void uacpi_kernel_unlock_spinlock(uacpi_handle handle, uacpi_cpu_flags flags) {
	uacpi_spinlock *sl = handle;
	irq_spinlock_release(&sl->lock, flags);
}

/*
 * Mutex — simple spin-based mutex for the single-core boot stage
 */
typedef struct {
	irq_spinlock_t lock;
	uacpi_bool held;
} uacpi_mutex;

uacpi_handle uacpi_kernel_create_mutex(void) {
	uacpi_mutex *m = uacpi_kernel_alloc(sizeof(uacpi_mutex));
	if(!m) return 0;
	m->lock.lock = 0;
	m->held = 0;
	return m;
}

void uacpi_kernel_free_mutex(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

uacpi_status uacpi_kernel_acquire_mutex(uacpi_handle handle, uacpi_u16 timeout) {
	uacpi_mutex *m = handle;

	if(timeout == 0) {
		/* Non-blocking try */
		irq_flags_t irq_flags = irq_spinlock_acquire(&m->lock);
		if(m->held) {
			irq_spinlock_release(&m->lock, irq_flags);
			return UACPI_STATUS_TIMEOUT;
		}
		m->held = 1;
		irq_spinlock_release(&m->lock, irq_flags);
		return UACPI_STATUS_OK;
	}

	/* Busy-wait with timeout */
	uacpi_u64 deadline = 0;
	if(timeout != 0xFFFF) deadline = clocksource_ns() + (uacpi_u64)timeout * 1000000;

	for(;;) {
		irq_flags_t irq_flags = irq_spinlock_acquire(&m->lock);
		if(!m->held) {
			m->held = 1;
			irq_spinlock_release(&m->lock, irq_flags);
			return UACPI_STATUS_OK;
		}
		irq_spinlock_release(&m->lock, irq_flags);

		if(timeout != 0xFFFF && clocksource_ns() >= deadline)
			return UACPI_STATUS_TIMEOUT;

		__asm__ volatile("pause");
	}
}

void uacpi_kernel_release_mutex(uacpi_handle handle) {
	uacpi_mutex *m = handle;
	irq_flags_t irq_flags = irq_spinlock_acquire(&m->lock);
	m->held = 0;
	irq_spinlock_release(&m->lock, irq_flags);
}

/*
 * Event (counting semaphore)
 */
typedef struct {
	irq_spinlock_t lock;
	uacpi_u32 count;
} uacpi_event;

uacpi_handle uacpi_kernel_create_event(void) {
	uacpi_event *e = uacpi_kernel_alloc(sizeof(uacpi_event));
	if(!e) return 0;
	e->lock.lock = 0;
	e->count = 0;
	return e;
}

void uacpi_kernel_free_event(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

uacpi_bool uacpi_kernel_wait_for_event(uacpi_handle handle, uacpi_u16 timeout) {
	uacpi_event *e = handle;

	uacpi_u64 deadline = 0;
	if(timeout != 0xFFFF) deadline = clocksource_ns() + (uacpi_u64)timeout * 1000000;

	for(;;) {
		irq_flags_t irq_flags = irq_spinlock_acquire(&e->lock);
		if(e->count > 0) {
			e->count--;
			irq_spinlock_release(&e->lock, irq_flags);
			return 1;
		}
		irq_spinlock_release(&e->lock, irq_flags);

		if(timeout != 0xFFFF && clocksource_ns() >= deadline)
			return 0;

		__asm__ volatile("pause");
	}
}

void uacpi_kernel_signal_event(uacpi_handle handle) {
	uacpi_event *e = handle;
	irq_flags_t irq_flags = irq_spinlock_acquire(&e->lock);
	e->count++;
	irq_spinlock_release(&e->lock, irq_flags);
}

void uacpi_kernel_reset_event(uacpi_handle handle) {
	uacpi_event *e = handle;
	irq_flags_t irq_flags = irq_spinlock_acquire(&e->lock);
	e->count = 0;
	irq_spinlock_release(&e->lock, irq_flags);
}

/*
 * Firmware request (breakpoint / fatal)
 */
uacpi_status uacpi_kernel_handle_firmware_request(uacpi_firmware_request *req) {
	if(req->type == UACPI_FIRMWARE_REQUEST_TYPE_FATAL) {
		printk("uacpi: firmware fatal: type=%u code=%u arg=%llu\n",
					   req->fatal.type, req->fatal.code,
					   (unsigned long long)req->fatal.arg);
		panic("uacpi: firmware fatal");
	}
	return UACPI_STATUS_OK;
}

/*
 * PCI config space access
 */
struct uacpi_pci_handle {
	uacpi_pci_address addr;
	size_t config_size;
};

uacpi_status uacpi_kernel_pci_device_open(
	uacpi_pci_address addr, uacpi_handle *out
) {
	if(!out) return UACPI_STATUS_INVALID_ARGUMENT;
	size_t config_size = pci_config_space_size(addr.segment, addr.bus);
	if(config_size == 0)
		return UACPI_STATUS_NOT_FOUND;
	struct uacpi_pci_handle *h = uacpi_kernel_alloc(sizeof(*h));
	if(!h) return UACPI_STATUS_OUT_OF_MEMORY;
	h->addr = addr;
	h->config_size = config_size;
	*out = h;
	return UACPI_STATUS_OK;
}

void uacpi_kernel_pci_device_close(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

#define PCI_READ_WIDTH(n)                                                     \
	uacpi_status uacpi_kernel_pci_read##n(                                      \
		uacpi_handle handle, uacpi_size offset, uacpi_u##n *value                \
	) {                                                                          \
		struct uacpi_pci_handle *h = handle;                                       \
		if(!h || !value || offset > h->config_size - ((n) / 8))                    \
			return UACPI_STATUS_INVALID_ARGUMENT;                                    \
		*value = pci_read_config_segment(h->addr.segment, h->addr.bus,             \
							 h->addr.device, h->addr.function, (uint16_t)offset, (n) / 8); \
		return UACPI_STATUS_OK;                                                    \
	}

PCI_READ_WIDTH(8)
PCI_READ_WIDTH(16)
PCI_READ_WIDTH(32)

#define PCI_WRITE_WIDTH(n)                                                    \
	uacpi_status uacpi_kernel_pci_write##n(                                     \
		uacpi_handle handle, uacpi_size offset, uacpi_u##n value                 \
	) {                                                                          \
		struct uacpi_pci_handle *h = handle;                                       \
		if(!h || offset > h->config_size - ((n) / 8))                              \
			return UACPI_STATUS_INVALID_ARGUMENT;                                    \
		pci_write_config_segment(h->addr.segment, h->addr.bus, h->addr.device,     \
						 h->addr.function, (uint16_t)offset, value, (n) / 8);         \
		return UACPI_STATUS_OK;                                                    \
	}

PCI_WRITE_WIDTH(8)
PCI_WRITE_WIDTH(16)
PCI_WRITE_WIDTH(32)

/*
 * SystemIO (port IO) mapping
 *
 * On x86, IO ports don't need "mapping" — the handle just
 * stores the base address.
 */
typedef struct {
	uacpi_io_addr base;
	uacpi_size length;
} uacpi_io_handle;

uacpi_status uacpi_kernel_io_map(
	uacpi_io_addr base, uacpi_size len, uacpi_handle *out
) {
	if(!out || len == 0 || base > UINT16_MAX
			|| len > (uacpi_size)UINT16_MAX + 1 - base)
		return UACPI_STATUS_INVALID_ARGUMENT;
	uacpi_io_handle *h = uacpi_kernel_alloc(sizeof(*h));
	if(!h) return UACPI_STATUS_OUT_OF_MEMORY;
	h->base = base;
	h->length = len;
	*out = h;
	return UACPI_STATUS_OK;
}

void uacpi_kernel_io_unmap(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

#define IO_READ(n)                                                             \
	uacpi_status uacpi_kernel_io_read##n(                                        \
		uacpi_handle handle, uacpi_size offset, uacpi_u##n *out                   \
	) {                                                                          \
		uacpi_io_handle *h = handle;                                               \
		if(!h || !out || h->length < ((n) / 8)                                    \
				|| offset > h->length - ((n) / 8))                                    \
			return UACPI_STATUS_INVALID_ARGUMENT;                                    \
		*out = io_read##n((uint16_t)(h->base + offset));                           \
		return UACPI_STATUS_OK;                                                    \
	}

IO_READ(8)
IO_READ(16)
IO_READ(32)

#define IO_WRITE(n)                                                            \
	uacpi_status uacpi_kernel_io_write##n(                                       \
		uacpi_handle handle, uacpi_size offset, uacpi_u##n val                    \
	) {                                                                          \
		uacpi_io_handle *h = handle;                                               \
		if(!h || h->length < ((n) / 8)                                             \
				|| offset > h->length - ((n) / 8))                                    \
			return UACPI_STATUS_INVALID_ARGUMENT;                                    \
		io_write##n((uint16_t)(h->base + offset), val);                            \
		return UACPI_STATUS_OK;                                                    \
	}

IO_WRITE(8)
IO_WRITE(16)
IO_WRITE(32)

/*
 * Interrupt handler — SCI and other ACPI interrupts
 */
#define UACPI_HANDLER_MAX 4

static struct {
	uacpi_interrupt_handler handler;
	uacpi_handle ctx;
	uacpi_u32 irq;
	uint8_t vector;
	bool installed;
	bool unregistering;
} uacpi_handlers[UACPI_HANDLER_MAX];
static irq_spinlock_t uacpi_handler_lock;

static struct intr_regs_frame *uacpi_dispatch(struct intr_regs_frame *frame, void *data) {
	(void)frame;
	uintptr_t idx = (uintptr_t)data;
	uacpi_handlers[idx].handler(uacpi_handlers[idx].ctx);
	return frame;
}

uacpi_status uacpi_kernel_install_interrupt_handler(
	uacpi_u32 irq, uacpi_interrupt_handler handler,
	uacpi_handle ctx, uacpi_handle *out_irq_handle
) {
	if(!handler || !out_irq_handle)
		return UACPI_STATUS_INVALID_ARGUMENT;
	uintptr_t ctrl_data;
	uint32_t gsi;
	if(ioapic_sci_irq_route(irq, &ctrl_data, &gsi) != 0)
		return UACPI_STATUS_INVALID_ARGUMENT;
	int idx = -1;
	irq_flags_t irq_flags = irq_spinlock_acquire(&uacpi_handler_lock);
	for(int i = 0; i < UACPI_HANDLER_MAX; i++) {
		if(!uacpi_handlers[i].installed && !uacpi_handlers[i].unregistering) {
			idx = i;
			break;
		}
	}
	if(idx < 0) {
		irq_spinlock_release(&uacpi_handler_lock, irq_flags);
		return UACPI_STATUS_OUT_OF_MEMORY;
	}

	uacpi_handlers[idx].handler = handler;
	uacpi_handlers[idx].ctx = ctx;
	uacpi_handlers[idx].irq = gsi;
	uint8_t vector = 0x30 + idx;
	uacpi_handlers[idx].vector = vector;
	uacpi_handlers[idx].installed = true;
	irq_spinlock_release(&uacpi_handler_lock, irq_flags);
	if(irq_register(vector, uacpi_dispatch, (void *)(uintptr_t)idx,
			&g_ioapic_controller, ctrl_data) != 0) {
		irq_flags = irq_spinlock_acquire(&uacpi_handler_lock);
		uacpi_handlers[idx].handler = NULL;
		uacpi_handlers[idx].ctx = NULL;
		uacpi_handlers[idx].irq = 0;
		uacpi_handlers[idx].vector = 0;
		uacpi_handlers[idx].installed = false;
		irq_spinlock_release(&uacpi_handler_lock, irq_flags);
		return UACPI_STATUS_INTERNAL_ERROR;
	}

	*out_irq_handle = &uacpi_handlers[idx];
	return UACPI_STATUS_OK;
}

uacpi_status uacpi_kernel_uninstall_interrupt_handler(
	uacpi_interrupt_handler handler, uacpi_handle irq_handle
) {
	if(!irq_handle) return UACPI_STATUS_INVALID_ARGUMENT;
	uintptr_t handle_addr = (uintptr_t)irq_handle;
	uintptr_t handlers_base = (uintptr_t)&uacpi_handlers[0];
	uintptr_t handlers_end = (uintptr_t)&uacpi_handlers[UACPI_HANDLER_MAX];
	if(handle_addr < handlers_base || handle_addr >= handlers_end
			|| (handle_addr - handlers_base) % sizeof(uacpi_handlers[0]) != 0)
		return UACPI_STATUS_INVALID_ARGUMENT;
	uintptr_t idx =
		(handle_addr - handlers_base) / sizeof(uacpi_handlers[0]);
	irq_flags_t irq_flags = irq_spinlock_acquire(&uacpi_handler_lock);
	if(!uacpi_handlers[idx].installed
			|| uacpi_handlers[idx].unregistering
			|| uacpi_handlers[idx].handler != handler) {
		irq_spinlock_release(&uacpi_handler_lock, irq_flags);
		return UACPI_STATUS_INVALID_ARGUMENT;
	}
	uacpi_handlers[idx].unregistering = true;
	irq_spinlock_release(&uacpi_handler_lock, irq_flags);

	if(irq_unregister(uacpi_handlers[idx].vector, uacpi_dispatch,
			(void *)idx) != 0) {
		irq_flags = irq_spinlock_acquire(&uacpi_handler_lock);
		uacpi_handlers[idx].unregistering = false;
		irq_spinlock_release(&uacpi_handler_lock, irq_flags);
		return UACPI_STATUS_INTERNAL_ERROR;
	}

	irq_flags = irq_spinlock_acquire(&uacpi_handler_lock);
	uacpi_handlers[idx].handler = NULL;
	uacpi_handlers[idx].ctx = NULL;
	uacpi_handlers[idx].irq = 0;
	uacpi_handlers[idx].vector = 0;
	uacpi_handlers[idx].installed = false;
	uacpi_handlers[idx].unregistering = false;
	irq_spinlock_release(&uacpi_handler_lock, irq_flags);
	return UACPI_STATUS_OK;
}

/*
 * 当前内核尚无可从 hard IRQ 安全投递、并支持 drain 的 worker。
 * 明确拒绝 deferred work，避免把 AML/GPE/Notify handler 同步跑在中断上下文。
 * table、namespace 和设备发现不依赖该接口；启用 ACPI event 前必须补齐 worker。
 */
uacpi_status uacpi_kernel_schedule_work(
	uacpi_work_type type, uacpi_work_handler handler, uacpi_handle ctx
) {
	(void)type;
	(void)handler;
	(void)ctx;
	return UACPI_STATUS_UNIMPLEMENTED;
}

uacpi_status uacpi_kernel_wait_for_work_completion(void) {
	/* schedule_work 从不接受任务；irq_unregister() 已同步等待 dispatch 退出。 */
	return UACPI_STATUS_OK;
}
