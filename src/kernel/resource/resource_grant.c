#include <kernel/physical_resource_registry.h>
#include <kernel/resource_grant.h>
#include <kernel/resource_grant_mmio.h>
#include <kernel/resource_grant_irq.h>

#include <zero/errno.h>

#include <zero/experimental/resource_grant.h>

static resource_grant_t grants[RESOURCE_GRANT_CAPACITY];
static uint64_t generation_counter;

static uint64_t kind_rights_mask(uint16_t kind) {
	switch(kind) {
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO:
		return ZERO_EXPERIMENTAL_RESOURCE_GRANT_PIO_RIGHT_MASK;
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO:
		return ZERO_EXPERIMENTAL_RESOURCE_GRANT_MMIO_RIGHT_MASK;
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ:
		return ZERO_EXPERIMENTAL_RESOURCE_GRANT_IRQ_RIGHT_MASK;
	default:
		return 0;
	}
}

static bool rights_valid(uint16_t kind, uint64_t rights) {
	uint64_t allowed = kind_rights_mask(kind)
		| ZERO_EXPERIMENTAL_RESOURCE_GRANT_RIGHT_CLOSE;
	return rights != 0 && (rights & ~allowed) == 0;
}

/*
 * 形状规则。根 grant 描述的是**空间**（例如整段 GSI 编号空间），派生出来的是
 * **具体资源**；两者的形状要求不同，混成一条规则会让 IRQ 根无法建立。
 */
static bool shape_valid(uint16_t kind, uint64_t base, uint64_t length,
		bool is_root) {
	if(length == 0) return false;
	if(base > UINT64_MAX - length) return false;
	switch(kind) {
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_PIO:
		return base + length <= 0x10000ULL;
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ:
		if(is_root) return base == 0 && length <= RESOURCE_GRANT_ISA_IRQ_LIMIT;
		/* 一条 GSI 一项；ISA 号必须落在内核承认的范围里。 */
		return length == 1 && base < RESOURCE_GRANT_ISA_IRQ_LIMIT;
	case ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO:
		return base % RESOURCE_GRANT_MMIO_PAGE_SIZE == 0
			&& length % RESOURCE_GRANT_MMIO_PAGE_SIZE == 0;
	default:
		return false;
	}
}

static bool overlaps(uint64_t a_base, uint64_t a_length, uint64_t b_base,
		uint64_t b_length) {
	return a_base < b_base + b_length && b_base < a_base + a_length;
}

static int slot_alloc(uint16_t kind, uint64_t base, uint64_t length,
		uint64_t rights, uint16_t parent, uint32_t *out_index) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_CAPACITY; i++) {
		if(grants[i].state == RESOURCE_GRANT_STATE_ACTIVE) continue;
		grants[i] = (resource_grant_t) {
			.state = RESOURCE_GRANT_STATE_ACTIVE,
			.kind = kind,
			.parent = parent,
			.base = base,
			.length = length,
			.rights = rights,
			.generation = ++generation_counter,
		};
		*out_index = i;
		return 0;
	}
	return -ENOSPC;
}

void resource_grant_table_reset(void) {
	for(uint32_t i = 0; i < RESOURCE_GRANT_CAPACITY; i++)
		grants[i] = (resource_grant_t) {0};
	generation_counter = 0;
}

int resource_grant_root_create(uint16_t kind, uint64_t base, uint64_t length,
		uint64_t rights, uint32_t *out_index) {
	if(!out_index || !rights_valid(kind, rights)
			|| !shape_valid(kind, base, length, true))
		return -EINVAL;
	/* 根之间也不能重叠：三种空间各自只有一个根。 */
	for(uint32_t i = 0; i < RESOURCE_GRANT_CAPACITY; i++) {
		if(grants[i].state != RESOURCE_GRANT_STATE_ACTIVE) continue;
		if(grants[i].parent != RESOURCE_GRANT_NO_PARENT) continue;
		if(grants[i].kind == kind
				&& overlaps(base, length, grants[i].base, grants[i].length))
			return -EEXIST;
	}
	return slot_alloc(kind, base, length, rights, RESOURCE_GRANT_NO_PARENT,
		out_index);
}

int resource_grant_create(uint32_t space, uint64_t base, uint64_t length,
		uint64_t rights, uint32_t *out_index) {
	if(!out_index || space >= RESOURCE_GRANT_CAPACITY)
		return -EINVAL;
	resource_grant_t *p = &grants[space];
	if(p->state != RESOURCE_GRANT_STATE_ACTIVE) return -EKEYREVOKED;
	/* 没有转授链：只有根空间能创建 leaf。 */
	if(p->parent != RESOURCE_GRANT_NO_PARENT) return -EPERM;
	if(!rights_valid(p->kind, rights))
		return -EINVAL;
	/* 1. 子集：先于形状判断，因为"越出父范围"是更准确的诊断。 */
	if(base < p->base || base - p->base > p->length
			|| length > p->length - (base - p->base))
		return -ERANGE;
	/* 2. 权利衰减 */
	if((rights & p->rights) != rights) return -EPERM;
	if(!shape_valid(p->kind, base, length, false))
		return -EINVAL;
	/*
	 * protected 区间（ECAM 等 Kernel 独占窗口、RAM/BUDDY、firmware）不得再派发一次：
	 * 否则 root 可以把同一段物理内存造出第二个可写持有者。
	 *
	 * 这里**不查** DIRECT_MAP_ALIAS：那条区间是 [0, direct_map_phys_limit) 的整段
	 * 别名窗口，连 PCI MMIO hole 一起盖住，而 MMIO hole 恰恰是要派发给设备的
	 * （framebuffer BAR0 在 0xfd000000）。真正的"同一段内存不能被两个持有者写"
	 * 已由逐条的 RAM/BUDDY/KERNEL/FIRMWARE 区间承担。
	 *
	 * 锁序：此处持 grant_lock，再取 registry 锁；registry 侧不得回调 grant。
	 */
	if(p->kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO) {
		int protected = physical_resource_registry_check_protected(base, length,
			PHYSICAL_RESOURCE_PROTECTED_RAM | PHYSICAL_RESOURCE_PROTECTED_BUDDY
			| PHYSICAL_RESOURCE_PROTECTED_KERNEL
			| PHYSICAL_RESOURCE_PROTECTED_FIRMWARE);
		if(protected != 0) return protected;
	}
	/* 3. 同一根空间下活跃 leaf 不得重叠 */
	for(uint32_t i = 0; i < RESOURCE_GRANT_CAPACITY; i++) {
		if(grants[i].state != RESOURCE_GRANT_STATE_ACTIVE) continue;
		if(grants[i].parent != space) continue;
		if(overlaps(base, length, grants[i].base, grants[i].length))
			return -EBUSY;
	}
	return slot_alloc(p->kind, base, length, rights, (uint16_t)space,
		out_index);
}

int resource_grant_lease(uint32_t index) {
	if(index >= RESOURCE_GRANT_CAPACITY) return -EINVAL;
	resource_grant_t *g = &grants[index];
	if(g->state != RESOURCE_GRANT_STATE_ACTIVE) return -EKEYREVOKED;
	if(g->leases == UINT32_MAX) return -EOVERFLOW;
	g->leases++;
	return 0;
}

int resource_grant_unlease(uint32_t index) {
	if(index >= RESOURCE_GRANT_CAPACITY) return -EINVAL;
	resource_grant_t *g = &grants[index];
	if(g->state == RESOURCE_GRANT_STATE_FREE) return -EINVAL;
	if(g->leases == 0) return -EINVAL;
	g->leases--;
	return 0;
}

static int release_tree(uint32_t index) {
	resource_grant_t *g = &grants[index];
	if(g->state != RESOURCE_GRANT_STATE_ACTIVE) return 0;
	if(g->leases != 0) return -EBUSY;
	/* 先撤后代，再撤自己：后置条件必须由深到浅都成立。 */
	for(uint32_t i = 0; i < RESOURCE_GRANT_CAPACITY; i++) {
		if(grants[i].state != RESOURCE_GRANT_STATE_ACTIVE) continue;
		if(grants[i].parent != index) continue;
		int ret = release_tree(i);
		if(ret != 0) return ret;
	}
	/* IRQ leaf 带着向量与路由：撤销时必须一起归还，否则向量泄漏。 */
	if(g->kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_IRQ)
		(void)resource_grant_irq_release_slot(index);
	/* MMIO 的活映射由 lease 挡住撤销；到这里还有残留就是记账错了。 */
	if(g->kind == ZERO_EXPERIMENTAL_RESOURCE_GRANT_KIND_MMIO)
		resource_grant_mmio_release_slot(index);
	g->state = RESOURCE_GRANT_STATE_RELEASED;
	g->generation = ++generation_counter;
	return 0;
}

int resource_grant_release(uint32_t index) {
	if(index >= RESOURCE_GRANT_CAPACITY) return -EINVAL;
	if(grants[index].state == RESOURCE_GRANT_STATE_FREE) return -EINVAL;
	return release_tree(index);
}

/* 引擎本地的故障位：范围被占但已无句柄可撤时标记，供 orphan 计数使用。 */
#define RESOURCE_GRANT_ORPHANED (UINT32_C(1) << 0)

static uint32_t orphaned;

void resource_grant_release_or_orphan(uint32_t index) {
	if(index < RESOURCE_GRANT_CAPACITY && release_tree(index) == -EBUSY) {
		/* 保持 ACTIVE：范围确实还被占用，只是再没有句柄能撤它。 */
		if(!(grants[index].fault_flags & RESOURCE_GRANT_ORPHANED)) orphaned++;
		grants[index].fault_flags |= RESOURCE_GRANT_ORPHANED;
	}
}

uint32_t resource_grant_orphan_count(void) {
	return orphaned;
}

bool resource_grant_generation_valid(uint32_t slot, uint64_t generation) {
	uint64_t current = 0;
	if(resource_grant_describe(slot, NULL, NULL, NULL, NULL, NULL,
			&current) != 0)
		return false;
	return current == generation;
}

int resource_grant_describe(uint32_t index, uint16_t *kind, uint64_t *base,
		uint64_t *length, uint64_t *rights, uint64_t *parent_slot,
		uint64_t *generation) {
	if(index >= RESOURCE_GRANT_CAPACITY) return -EINVAL;
	resource_grant_t *g = &grants[index];
	if(g->state == RESOURCE_GRANT_STATE_FREE) return -EINVAL;
	if(kind) *kind = g->kind;
	if(base) *base = g->base;
	if(length) *length = g->length;
	if(rights) *rights = g->rights;
	if(parent_slot)
		*parent_slot = g->parent == RESOURCE_GRANT_NO_PARENT ? 0
			: g->parent + 1;
	if(generation) *generation = g->generation;
	return 0;
}

int resource_grant_test_inject_lease(uint32_t index) {
	if(index >= RESOURCE_GRANT_CAPACITY) return -EINVAL;
	if(grants[index].state != RESOURCE_GRANT_STATE_ACTIVE) return -EINVAL;
	grants[index].leases++;
	return 0;
}
