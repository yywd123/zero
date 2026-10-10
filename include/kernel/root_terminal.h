#pragma once

/* 只包含冻结scalar；terminal不得借读thread/process、frame或stack。 */
typedef enum root_main_source {
	ROOT_MAIN_UNKNOWN,
	ROOT_MAIN_THREAD_EXIT,
	ROOT_MAIN_PROCESS_EXIT,
	ROOT_MAIN_PROCESS_TERMINATE,
	ROOT_MAIN_THREAD_TERMINATE,
	ROOT_MAIN_USER_FAULT,
	ROOT_MAIN_PROCESS_DYING,
	ROOT_MAIN_ADDRESS_SPACE_UNAVAILABLE,
} root_main_source_t;

typedef struct root_main_event {
	root_main_source_t source;
	bool status_known;
	int64_t status;
} root_main_event_t;

typedef struct root_terminal_facts {
	root_main_event_t main;
	bool primary_present;
	uint32_t primary_reason;
	bool primary_status_known;
	int64_t primary_status;
	uint32_t claimant_cpu;
} root_terminal_facts_t;
