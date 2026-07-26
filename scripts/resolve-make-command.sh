#!/bin/sh
set -eu

candidate=${MAKE_COMMAND:-make}
case $candidate in
	*/*) command_path=$candidate; command_name=${candidate##*/} ;;
	*) command_name=$candidate; command_path=$(command -v "$candidate" 2>/dev/null || true) ;;
esac

case $command_name in
	make|gmake) ;;
	*) printf 'Gate: MAKE_COMMAND basename must be make or gmake\n' >&2; exit 1 ;;
esac
if [ -z "$command_path" ] || [ ! -x "$command_path" ]; then
	printf 'Gate: MAKE_COMMAND is not an executable make program\n' >&2
	exit 1
fi

path_command=$(command -v "$command_name" 2>/dev/null || true)
resolved_command=$(realpath "$command_path" 2>/dev/null || true)
resolved_path_command=$(realpath "$path_command" 2>/dev/null || true)
if [ -z "$resolved_command" ] || [ "$resolved_command" != "$resolved_path_command" ]; then
	printf 'Gate: MAKE_COMMAND does not match PATH realpath for %s\n' \
		"$command_name" >&2
	exit 1
fi

printf '%s\n' "$resolved_command"
