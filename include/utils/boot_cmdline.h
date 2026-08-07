#pragma once

const char *boot_cmdline_lookup(const char *load_options, const char *key);

typedef struct boot_cmdline_kv {
	const char *key;
	size_t key_length;
	const char *value;
	size_t value_length;
} boot_cmdline_kv_t;

/* Parses one bounded ASCII newline-delimited key=value record. */
int boot_cmdline_next_kv(const char *buffer, size_t length, size_t *offset,
	boot_cmdline_kv_t *out);
int boot_cmdline_parse_uint(const char *value, size_t length,
	uint64_t *out_value);
bool boot_cmdline_peek(const char *s, const char *prefix);
bool boot_cmdline_consume_prefix(const char **s, const char *prefix);
/*
 * 从 *s 解析一个有符号十进制整数，成功后推进 *s。
 * 失败时不推进 *s，并把 *out_value 清零。
 * 返回: 0 成功,-EINVAL 参数无效或没有数字,-ERANGE 超出 int64_t。
 */
int boot_cmdline_parse_int(const char **s, int64_t *out_value);
