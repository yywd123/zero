#!/bin/sh
set -eu

outputs=
trap 'rm -f $outputs' 0 HUP INT TERM

for cc in gcc clang; do
	output=${TMPDIR:-/tmp}/zero-registry-actor-test.$cc.$$
	outputs="$outputs $output"
	printf 'registry actor host test: compiler=%s\n' "$cc"
	"$cc" -std=c23 -Wall -Wextra -Werror -DZERO_HOST_TEST \
		-Iinclude -include include/base.h \
		user/service/registry_backend.c user/service/registry_actor.c \
		src/service/registry/registry.c src/service/registry/registry_wire.c \
		src/service/registry/registry_worker.c hosttests/registry_actor_test.c \
		-o "$output"
	"$output"
done
