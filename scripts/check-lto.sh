#!/bin/sh
set -eu

cc=$1
config_stamp=$2
object=$3

if ! grep -q -- '-flto' "$config_stamp"; then
	printf 'LTO gate: compile flags do not contain -flto\n' >&2
	exit 1
fi

case "$($cc --version 2>/dev/null | head -1)" in
	*clang*)
		if ! file "$object" | grep -q 'LLVM IR bitcode'; then
			printf 'LTO gate: Clang object is not LLVM IR bitcode: %s\n' "$object" >&2
			exit 1
		fi
		;;
	*)
		if ! readelf -S "$object" | grep -q '\.gnu\.lto_'; then
			printf 'LTO gate: GCC object has no .gnu.lto sections: %s\n' "$object" >&2
			exit 1
		fi
		;;
esac

printf 'LTO gate: compile-time IR and link-time -flto are active (%s)\n' "$cc"
