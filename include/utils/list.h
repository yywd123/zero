#pragma once

typedef struct list_node_t {
	struct list_node_t *next;
} list_node_t;	//	仅允许在定义链表头时直接使用该类型定义

static inline list_node_t *list_next_node(list_node_t *node) {
	return node->next;
}

// 在对list没有顺序要求的情况下尽量使用prepend append会遍历至链表尾部 开销大

void list_prepend(list_node_t *head, list_node_t *node);
void list_append(list_node_t *head, list_node_t *node);
list_node_t *list_remove(list_node_t *head, list_node_t *node);
list_node_t *list_get_node(list_node_t *head, size_t index);
list_node_t *list_get_last_node(list_node_t *head);

int list_length(list_node_t *head);

void list_make_circular(list_node_t *head);