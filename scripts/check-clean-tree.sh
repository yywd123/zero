#!/bin/sh
set -eu

if ! git rev-parse --verify HEAD >/dev/null 2>&1; then
	printf 'release gate: repository has no resolvable HEAD\n' >&2
	exit 1
fi

dirty=$(git status --porcelain=v1 --untracked-files=normal)
if [ -n "$dirty" ]; then
	printf 'release gate: worktree is dirty; commit or explicitly archive changes first\n' >&2
	printf '%s\n' "$dirty" >&2
	exit 1
fi

printf 'release gate: clean tree at %s\n' "$(git rev-parse HEAD)"
