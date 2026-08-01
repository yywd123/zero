#!/bin/sh
set -eu

outputs=
trap 'rm -f $outputs' 0 HUP INT TERM

for cc in gcc clang; do
	output=${TMPDIR:-/tmp}/zero-supervisor-backend-test.$cc.$$
	outputs="$outputs $output"
	printf 'supervisor backend host test: compiler=%s\n' "$cc"
	"$cc" -std=c23 -Wall -Wextra -Werror -DZERO_HOST_TEST \
		-Iinclude -include include/base.h \
		user/service/supervisor_backend.c hosttests/supervisor_backend_test.c \
		-o "$output"
	"$output"
done
