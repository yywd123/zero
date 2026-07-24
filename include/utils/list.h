/*
 * 侵入式双向循环链表
 *
 * 链表节点 (list_node_t) 嵌入在目标结构体内部,不单独分配
 * 使用 container_of 从节点地址反推所属结构体地址
 *
 * 示例:
 *   thread_t *thread = container_of(node, thread_t, run_queue_node);
 *   已知 node 是某个 thread_t 的 run_queue_node 成员,反推出该 thread_t 的指针
 *
 * container_of 使用了 GCC 的 typeof 和语句表达式扩展 (include/base.h)
 */
#pragma once

/*
 * 我们会在进入内核后尽早遍历并初始化被此宏修饰的全局链表头
 * GLOBAL_LIST_HEAD 将变量放入特殊的 .__glob_list section,
 * efi_entry.c 的 init_global_list_heads() 负责初始化它们
 */
#define GLOBAL_LIST_HEAD __attribute__((section(".__glob_list")))

typedef struct list_node_t {
	struct list_node_t *prev;
	struct list_node_t *next;
} list_node_t;

// head的prev/next指向自身 表示空链表
static inline void list_init(list_node_t *head) {
	head->prev = head;
	head->next = head;
}

static inline bool list_empty(list_node_t *head) {
	return head->next == head;
}

static inline void __list_insert(list_node_t *node, list_node_t *prev,
																 list_node_t *next) {
	node->prev = prev;
	node->next = next;
	prev->next = node;
	next->prev = node;
}

static inline void list_prepend(list_node_t *head, list_node_t *node) {
	__list_insert(node, head, head->next);
}

static inline void list_append(list_node_t *head, list_node_t *node) {
	__list_insert(node, head->prev, head);
}

static inline void list_remove(list_node_t *node) {
	node->prev->next = node->next;
	node->next->prev = node->prev;
	list_init(node);
}

// 删除并返回head之后的第一个节点 空链表返回NULL
static inline list_node_t *list_pop(list_node_t *head) {
	if(list_empty(head)) return NULL;

	list_node_t *node = head->next;
	list_remove(node);
	return node;
}

#define list_next_entry(entry, node_member)                                    \
	(container_of(entry->node_member.next, typeof(*(entry)), node_member))

// 遍历
#define list_for_each(pos, head)                                               \
	for(pos = (head)->next; pos != (head); pos = pos->next)

// 带类型的遍历(__node为当前pos对应的节点)
#define list_for_each_entry(pos, head, node_member)                            \
	for(list_node_t *__node = (head)->next;                                      \
			__node && (pos = container_of(__node, typeof(*(pos)), node_member))      \
			&& __node != (head) && (__node = __node->next);)

static inline int list_length(list_node_t *head) {
	int length = 0;
	list_node_t *pos;
	list_for_each(pos, head) {
		++length;
	}
	return length;
}