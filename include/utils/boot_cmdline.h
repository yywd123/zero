#pragma once

const char *boot_cmdline_lookup(const char *load_options, const char *key);
bool boot_cmdline_peek(const char *s, const char *prefix);
bool boot_cmdline_consume_prefix(const char **s, const char *prefix);
/*
 * 从 *s 解析一个有符号十进制整数，成功后推进 *s。
 * 失败时不推进 *s，并把 *out_value 清零。
 * 返回: 0 成功,-EINVAL 参数无效或没有数字,-ERANGE 超出 int64_t。
 */
int boot_cmdline_parse_int(const char **s, int64_t *out_value);
