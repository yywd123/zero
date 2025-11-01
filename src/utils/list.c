#include <utils/list.h>
#include <utils/debug.h>

void list_prepend(list_node_t *head, list_node_t *node) {
	always_assert(head);
	always_assert(node);
	always_assert(head != node);

	node->next = head->next;
	head->next = node;
}

void list_append(list_node_t *head, list_node_t *node) {
	always_assert(head);
	always_assert(node);
	always_assert(head != node);

	list_node_t *last_node = list_get_last_node(head);
	bool is_circular = last_node->next == head;

	last_node->next = node;

	if(is_circular) node->next = head;
}

list_node_t *list_remove(list_node_t *head, list_node_t *node) {
	always_assert(head);
	always_assert(node);
	always_assert(head != node);

	list_node_t *entry = head;
	list_node_t *prev = NULL;

	while(entry) {
		if(entry == head && prev) return head;

		if(entry == node) {
			prev->next = entry->next;
			entry->next = NULL;

			return head;
		}

		prev = entry;
		entry = entry->next;
	}

	return head;
}

list_node_t *list_get_node(list_node_t *head, size_t index) {
	always_assert(head);

	list_node_t *entry = head->next;

	if(entry == head || entry == NULL) return NULL;

	while(entry && entry != head && index) {
		entry = entry->next;

		--index;
	}

	return index ? NULL : entry;
}

list_node_t *list_get_last_node(list_node_t *head) {
	always_assert(head);

	list_node_t *entry = head;

	while(entry->next) {
		if(entry->next == head) return entry;

		entry = entry->next;
	}

	return entry;
}

int list_length(list_node_t *head) {
	always_assert(head);

	int length = -1;
	list_node_t *entry = head;

	while(entry) {
		length++;
		entry = entry->next;

		if(entry == head) break;
	}

	return length;
}

void list_make_circular(list_node_t *head) {
	always_assert(head);

	list_get_last_node(head)->next = head;
}