#include <uacpi/kernel_api.h>
#include <uacpi/platform/arch_helpers.h>

#include <acpi/acpi.h>
#include <arch/x86_64/drv/hpet.h>
#include <kernel/clocksource.h>

#include <kernel/io.h>
#include <kernel/cpu.h>
#include <kernel/ioapic.h>
#include <kernel/intr.h>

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
 * Physical memory mapping
 * zero has a static higher-half direct map of all physical memory.
 */
void *uacpi_kernel_map(uacpi_phys_addr addr, uacpi_size len) {
	(void)len;
	return (void *)vmem_higher_half(addr);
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
 * Small (≤1K): slub kmalloc caches
 * Large:       buddy allocator (page-level)
 *
 * Free uses the page_t flags to distinguish pools:
 * PG_SLUB → slub_free, otherwise → buddy_free.
 */

void *uacpi_kernel_alloc(uacpi_size size) {
	if(size <= 1024) {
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
	if(!page) return 0;

	return (void *)vmem_higher_half_from_page(page);
}

void uacpi_kernel_free(void *mem) {
	if(!mem) return;

	page_t *page = vmem_higher_half_to_page(mem);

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
	/* per_cpu is set up early — use it as a unique per-core identifier */
	if(per_cpu) return (uacpi_thread_id)(uintptr_t)per_cpu->apic_id;
	return (uacpi_thread_id)0;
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
}

/*
 * Spinlock
 *
 * uACPI spinlock API requires saving/restoring CPU flags.
 * We store the flags alongside the lock word. The acquire/
 * release helpers manage both atomically via ASM.
 */
typedef struct {
	spinlock_t lock;
} uacpi_spinlock;

uacpi_handle uacpi_kernel_create_spinlock(void) {
	uacpi_spinlock *sl = uacpi_kernel_alloc(sizeof(uacpi_spinlock));
	if(!sl) return 0;
	sl->lock.lock = 0;
	sl->lock.rflags = 0;
	return sl;
}

void uacpi_kernel_free_spinlock(uacpi_handle handle) {
	uacpi_kernel_free(handle);
}

uacpi_cpu_flags uacpi_kernel_lock_spinlock(uacpi_handle handle) {
	uacpi_spinlock *sl = handle;
	uacpi_cpu_flags flags;
	__asm__ volatile("pushfq; popq %0" : "=r"(flags) :: "memory");
	spinlock_acquire(&sl->lock);
	return flags;
}

void uacpi_kernel_unlock_spinlock(uacpi_handle handle, uacpi_cpu_flags flags) {
	uacpi_spinlock *sl = handle;
	spinlock_release(&sl->lock);
	if(flags & 0x200) __asm__ volatile("sti" ::: "memory");
}

/*
 * Mutex — simple spin-based mutex for the single-core boot stage
 */
typedef struct {
	spinlock_t lock;
	uacpi_bool held;
} uacpi_mutex;

uacpi_handle uacpi_kernel_create_mutex(void) {
	uacpi_mutex *m = uacpi_kernel_alloc(sizeof(uacpi_mutex));
	if(!m) return 0;
	m->lock.lock = 0;
	m->lock.rflags = 0;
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
		spinlock_acquire(&m->lock);
		if(m->held) {
			spinlock_release(&m->lock);
			return UACPI_STATUS_TIMEOUT;
		}
		m->held = 1;
		spinlock_release(&m->lock);
		return UACPI_STATUS_OK;
	}

	/* Busy-wait with timeout */
	uacpi_u64 deadline = 0;
	if(timeout != 0xFFFF) deadline = clocksource_ns() + (uacpi_u64)timeout * 1000000;

	for(;;) {
		spinlock_acquire(&m->lock);
		if(!m->held) {
			m->held = 1;
			spinlock_release(&m->lock);
			return UACPI_STATUS_OK;
		}
		spinlock_release(&m->lock);

		if(timeout != 0xFFFF && clocksource_ns() >= deadline)
			return UACPI_STATUS_TIMEOUT;

		__asm__ volatile("pause");
	}
}

void uacpi_kernel_release_mutex(uacpi_handle handle) {
	uacpi_mutex *m = handle;
	spinlock_acquire(&m->lock);
	m->held = 0;
	spinlock_release(&m->lock);
}

/*
 * Event (counting semaphore)
 */
typedef struct {
	spinlock_t lock;
	uacpi_u32 count;
} uacpi_event;

uacpi_handle uacpi_kernel_create_event(void) {
	uacpi_event *e = uacpi_kernel_alloc(sizeof(uacpi_event));
	if(!e) return 0;
	e->lock.lock = 0;
	e->lock.rflags = 0;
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
		spinlock_acquire(&e->lock);
		if(e->count > 0) {
			e->count--;
			spinlock_release(&e->lock);
			return 1;
		}
		spinlock_release(&e->lock);

		if(timeout != 0xFFFF && clocksource_ns() >= deadline)
			return 0;

		__asm__ volatile("pause");
	}
}

void uacpi_kernel_signal_event(uacpi_handle handle) {
	uacpi_event *e = handle;
	spinlock_acquire(&e->lock);
	e->count++;
	spinlock_release(&e->lock);
}

void uacpi_kernel_reset_event(uacpi_handle handle) {
	uacpi_event *e = handle;
	spinlock_acquire(&e->lock);
	e->count = 0;
	spinlock_release(&e->lock);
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
};

uacpi_status uacpi_kernel_pci_device_open(
	uacpi_pci_address addr, uacpi_handle *out
) {
	struct uacpi_pci_handle *h = uacpi_kernel_alloc(sizeof(*h));
	if(!h) return UACPI_STATUS_OUT_OF_MEMORY;
	h->addr = addr;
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
		*value = pci_read_config(h->addr.bus, h->addr.device, h->addr.function,    \
								 (uint8_t)offset, (n) / 8);                         \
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
		pci_write_config(h->addr.bus, h->addr.device, h->addr.function,            \
						 (uint8_t)offset, value, (n) / 8);                          \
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
} uacpi_io_handle;

uacpi_status uacpi_kernel_io_map(
	uacpi_io_addr base, uacpi_size len, uacpi_handle *out
) {
	(void)len;
	uacpi_io_handle *h = uacpi_kernel_alloc(sizeof(*h));
	if(!h) return UACPI_STATUS_OUT_OF_MEMORY;
	h->base = base;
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
} uacpi_handlers[UACPI_HANDLER_MAX];
static int uacpi_handler_count;

static void uacpi_dispatch(intr_regs_frame_t *frame, void *data) {
	(void)frame;
	uintptr_t idx = (uintptr_t)data;
	uacpi_handlers[idx].handler(uacpi_handlers[idx].ctx);
}

uacpi_status uacpi_kernel_install_interrupt_handler(
	uacpi_u32 irq, uacpi_interrupt_handler handler,
	uacpi_handle ctx, uacpi_handle *out_irq_handle
) {
	if(uacpi_handler_count >= UACPI_HANDLER_MAX)
		return UACPI_STATUS_OUT_OF_MEMORY;

	int idx = uacpi_handler_count;
	uacpi_handlers[idx].handler = handler;
	uacpi_handlers[idx].ctx = ctx;
	uacpi_handlers[idx].irq = irq;

	uint8_t vector = 0x30 + idx;
	irq_register(vector, uacpi_dispatch, (void *)(uintptr_t)idx,
				 &g_ioapic_controller, irq);

	*out_irq_handle = &uacpi_handlers[idx];
	uacpi_handler_count++;
	return UACPI_STATUS_OK;
}

uacpi_status uacpi_kernel_uninstall_interrupt_handler(
	uacpi_interrupt_handler handler, uacpi_handle irq_handle
) {
	(void)handler;
	(void)irq_handle;
	return UACPI_STATUS_OK;
}

/*
 * Deferred work — not yet needed for basic table + namespace init
 */
uacpi_status uacpi_kernel_schedule_work(
	uacpi_work_type type, uacpi_work_handler handler, uacpi_handle ctx
) {
	(void)type;
	handler(ctx);
	return UACPI_STATUS_OK;
}

uacpi_status uacpi_kernel_wait_for_work_completion(void) {
	return UACPI_STATUS_OK;
}
