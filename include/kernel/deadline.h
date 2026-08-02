#pragma once

#include <utils/list.h>

/* Expiration currently runs from the timer interrupt path. Callbacks must be
 * IRQ-safe, bounded, nonblocking, and must not allocate. */
typedef void (*deadline_expire_t)(void *context, uint64_t generation);

#define DEADLINE_GLOBAL_CAPACITY 4096U
#define DEADLINE_IRQ_EXPIRE_BUDGET 32U

typedef enum {
	DEADLINE_NODE_DETACHED,
	DEADLINE_NODE_RESERVED,
	DEADLINE_NODE_ACCEPTED,
	DEADLINE_NODE_ATTACHED,
	DEADLINE_NODE_EXPIRING,
} deadline_node_state_t;

typedef struct deadline_node {
	list_node_t queue_node;
	uint64_t deadline_ns;
	uint64_t generation;
	deadline_expire_t expire;
	void *context;
	deadline_node_state_t state;
} deadline_node_t;

void deadline_init(void);
void deadline_node_init(deadline_node_t *node);
int deadline_attach(deadline_node_t *node, uint64_t deadline_ns,
	uint64_t generation, deadline_expire_t expire, void *context);
int deadline_reserve(deadline_node_t *node, uint64_t deadline_ns,
	uint64_t generation, deadline_expire_t expire, void *context);
bool deadline_accept(deadline_node_t *node, uint64_t generation,
	uint64_t now_ns);
bool deadline_try_activate(deadline_node_t *node, uint64_t generation);
bool deadline_detach(deadline_node_t *node, uint64_t generation);
/* Nonblocking detach for deferred operation cleanup. */
bool deadline_try_detach(deadline_node_t *node, uint64_t generation);
size_t deadline_process_expired(uint64_t now_ns);
size_t deadline_process_expired_budget(uint64_t now_ns, size_t budget,
	bool *out_more_expired);

#ifdef ZERO_HOST_TEST
typedef struct deadline_test_backend {
	void (*lock)(void);
	void (*unlock)(void);
} deadline_test_backend_t;

void deadline_set_test_backend(const deadline_test_backend_t *backend);
#endif
