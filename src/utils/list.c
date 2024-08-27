#include <utils/list.h>
#include <base.h>

list_node_t *list_next_node(list_node_t *node) {
	return node->next;
}

void list_append(list_node_t *head, list_node_t *node) {
	list_node_t *entry = head;
	while(entry->next) {
		entry = entry->next;
	}
	entry->next = node;
}

list_node_t *list_remove(list_node_t *head, list_node_t *node) {
	list_node_t *entry = head;
	list_node_t *prev = NULL;
	while(entry != NULL) {
		if(entry == node) {
			if(prev == NULL) {
				head = entry->next;
			} else {
				prev->next = entry->next;
			}
			// free(entry);
			return head;
		}
		prev = entry;
		entry = entry->next;
	}

  return head;
}
