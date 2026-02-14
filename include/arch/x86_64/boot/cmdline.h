#pragma once

#include <efi/efi.h>

#define BOOT_CMDLINE ((const char *)EFI_ASCII_LOAD_OPTION_ADDR)

static inline const char *boot_cmdline_get_value_pos(const char *key_name) {
	const char *pcmdline = BOOT_CMDLINE;
	const char *pkey = key_name;

	while(*pcmdline) {
		while(*pcmdline == ' ') ++pcmdline;
		if(!*pcmdline) break;

		if(*pcmdline == *pkey) {
			while(*pcmdline == *pkey) {
				++pcmdline;
				++pkey;
			}

			if(!*pkey || !*pcmdline || *pcmdline == ' ' || *pcmdline == '=')
				return pcmdline;
		}

		while(*pcmdline && *pcmdline != ' ') ++pcmdline;
	}

	return NULL;
}
