#!/bin/sh
set -eu

outputs=
trap 'rm -f $outputs' 0 HUP INT TERM

for cc in gcc clang; do
	output=${TMPDIR:-/tmp}/zero-registry-actor-v1-test.$cc.$$
	outputs="$outputs $output"
	printf 'registry actor host test: compiler=%s\n' "$cc"
	"$cc" -std=c23 -Wall -Wextra -Werror -DZERO_HOST_TEST \
		-Iinclude -include include/base.h \
		user/registry_backend_v1.c user/registry_actor_v1.c \
		src/service/registry_v1.c src/service/registry_v1_wire.c \
		src/service/registry_v1_worker.c hosttests/registry_actor_v1_test.c \
		-o "$output"
	"$output"
done
