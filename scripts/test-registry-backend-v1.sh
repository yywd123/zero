#!/bin/sh
set -eu

outputs=
trap 'rm -f $outputs' 0 HUP INT TERM

for cc in gcc clang; do
	output=${TMPDIR:-/tmp}/zero-registry-backend-v1-test.$cc.$$
	outputs="$outputs $output"
	printf 'registry backend host test: compiler=%s\n' "$cc"
	"$cc" -std=c23 -Wall -Wextra -Werror -DZERO_HOST_TEST \
		-Iinclude -include include/base.h \
		user/registry_backend_v1.c hosttests/registry_backend_v1_test.c \
		-o "$output"
	"$output"
done
