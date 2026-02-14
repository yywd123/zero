#pragma once

#include <kernel/machine_conf.h>

#include <mm/pmem.h>
#include <mm/vmem.h>

#define PAGE_P BIT(0)
#define PAGE_RW BIT(1)
#define PAGE_US BIT(2)
#define PAGE_WT BIT(3)
#define PAGE_CD BIT(4)
#define PAGE_AC BIT(5)
#define PAGE_PS BIT(7)
#define PAGE_NX BIT(63)

#define PGD_LA57_SHIFT (P4D_SHIFT + 9)
#define P4D_SHIFT (PUD_SHIFT + 9)
#define PUD_SHIFT (PMD_SHIFT + 9)
#define PMD_SHIFT (PTE_SHIFT + 9)
#define PTE_SHIFT MEM_4KSHIFT

typedef unsigned long page_entry_t;
typedef page_entry_t pgd_t;
typedef page_entry_t p4d_t;
typedef page_entry_t pud_t;
typedef page_entry_t pmd_t;
typedef page_entry_t pte_t;

static inline bool paging_is_la57() {
	return ((machine_conf_t *)MACHINE_CONF_ADDR)->config0 & MC_0_USE_LA57;
}

static inline int paging_pgd_index(uintptr_t address) {
	return (address >> PGD_LA57_SHIFT) & (0x1ff);
}

static inline int paging_p4d_index(uintptr_t address) {
	return (address >> P4D_SHIFT) & (0x1ff);
}

static inline int paging_pud_index(uintptr_t address) {
	return (address >> PUD_SHIFT) & (0x1ff);
}

static inline int paging_pmd_index(uintptr_t address) {
	return (address >> PMD_SHIFT) & (0x1ff);
}

static inline int paging_pte_index(uintptr_t address) {
	return (address >> PTE_SHIFT) & (0x1ff);
}

static inline pgd_t *paging_pgd_offset(pgd_t *pgd, uintptr_t address) {
	if(paging_is_la57()) return pgd + paging_pgd_index(address);

	return pgd;
}

static inline p4d_t *paging_p4d_offset(p4d_t *p4d, uintptr_t address) {
	return p4d + paging_p4d_index(address);
}

static inline pud_t *paging_pud_offset(pud_t *pud, uintptr_t address) {
	return pud + paging_pud_index(address);
}

static inline pmd_t *paging_pmd_offset(pmd_t *pmd, uintptr_t address) {
	return pmd + paging_pmd_index(address);
}

static inline pte_t *paging_pte_offset(pte_t *pte, uintptr_t address) {
	return pte + paging_pte_index(address);
}

static inline page_entry_t *paging_entry_to_table(page_entry_t entry_val) {
	return (page_entry_t *)vmem_higher_half(entry_val & ~MEM_4KMASK);
}

static inline p4d_t *paging_pgd_to_p4d(pgd_t *pgd) {
	if(paging_is_la57()) return paging_entry_to_table(*pgd);

	return pgd;
}

static inline pud_t *paging_p4d_to_pud(p4d_t *p4d) {
	return (pud_t *)paging_entry_to_table(*p4d);
}

static inline pmd_t *paging_pud_to_pmd(pud_t *pud) {
	return (pmd_t *)paging_entry_to_table(*pud);
}

static inline pte_t *paging_pmd_to_pte(pmd_t *pmd) {
	return (pte_t *)paging_entry_to_table(*pmd);
}

void paging_kpgd_clean_and_fit();
pgd_t *paging_get_kpgd();