#pragma once

const char *boot_cmdline_lookup(const char *load_options, const char *key);
bool boot_cmdline_peek(const char *s, const char *prefix);
bool boot_cmdline_consume_prefix(const char **s, const char *prefix);
int64_t boot_cmdline_parse_int(const char **s);
