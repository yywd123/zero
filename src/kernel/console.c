#include <kernel/console.h>
#include <kernel/log.h>
#include <utils/list.h>

GLOBAL_LIST_HEAD list_node_t g_console_list;

void console_register(console_t *con) {
	list_append(&g_console_list, &con->node);
	log_flush_to_console(con);
}

void console_unregister(console_t *con) {
	list_remove(&con->node);
}
