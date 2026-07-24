#!/bin/sh
set -eu

for toolchain in gcc clang; do
	case $toolchain in
		gcc) cc=gcc; cxx=g++ ;;
		clang) cc=clang; cxx=clang++ ;;
	esac
	for mode in debug release; do
		printf 'build matrix: compiler=%s mode=%s\n' "$toolchain" "$mode"
		make -B -j4 all CC="$cc" CXX="$cxx" BUILD_MODE="$mode"
		make run-unittest CC="$cc" CXX="$cxx" BUILD_MODE="$mode"
		make check-lto check-release-artifacts check-efi-reproducible \
			CC="$cc" CXX="$cxx" BUILD_MODE="$mode"
	done
done
