#!/bin/sh
set -eu

obj_dir=$1
build_triple=$2
epoch=$3
cc=$4
objcopy=$5
ovmf=$6
gate_commit=$7
commit=$(git rev-parse HEAD)
if [ -z "$gate_commit" ] || [ "$gate_commit" != "$commit" ]; then
	printf 'milestone snapshot: invoke through milestone-snapshot for this commit\n' >&2
	exit 1
fi
snapshot_dir="milestone-snapshots/$commit"
snapshot_parent=milestone-snapshots
staging_dir="$snapshot_parent/.${commit}.tmp.$$"
if [ -e "$snapshot_dir" ]; then
	printf 'milestone snapshot: archive already exists: %s\n' "$snapshot_dir" >&2
	exit 1
fi
mkdir -p "$snapshot_parent" "$staging_dir"
trap 'find "$staging_dir" -mindepth 1 -delete 2>/dev/null || true; rmdir "$staging_dir" 2>/dev/null || true' EXIT HUP INT TERM
cp "$obj_dir/libzero.so" "$obj_dir/zero.efi" "$staging_dir/"
cmp "$obj_dir/libzero.so" "$staging_dir/libzero.so"
cmp "$obj_dir/zero.efi" "$staging_dir/zero.efi"
python3 scripts/check-release-artifacts.py "$staging_dir/libzero.so" \
	"$staging_dir/zero.efi" "$epoch"
manifest="$staging_dir/manifest.txt"

{
	printf 'format=zero-milestone-snapshot-v1\n'
	printf 'scope=validated-software-qemu-q35-ovmf\n'
	printf 'formal_hardware_release=false\n'
	printf 'gate_profile=build-matrix,release-guest-100,interleaving-10,ahci-injection,efi-relocation,xapic-fallback,fatal-stop,partial-ap-fatal-stop-x2apic,partial-ap-fatal-stop-xapic\n'
	printf 'git_commit=%s\n' "$commit"
	printf 'git_tree=%s\n' "$(git rev-parse HEAD^{tree})"
	printf 'build_triple=%s\n' "$build_triple"
	printf 'source_date_epoch=%s\n' "$epoch"
	printf 'compiler=%s\n' "$($cc --version | head -1)"
	printf 'objcopy=%s\n' "$($objcopy --version | head -1)"
	printf 'qemu=%s\n' "$(qemu-system-x86_64 --version | head -1)"
	printf 'ovmf_sha256=%s\n' "$(sha256sum "$ovmf" | awk '{print $1}')"
	printf 'elf_build_id=%s\n' "$(readelf -n "$staging_dir/libzero.so" | awk '/Build ID:/ {print $3; exit}')"
	printf 'elf_sha256=%s\n' "$(sha256sum "$staging_dir/libzero.so" | awk '{print $1}')"
	printf 'efi_sha256=%s\n' "$(sha256sum "$staging_dir/zero.efi" | awk '{print $1}')"
} > "$manifest"
mv "$staging_dir" "$snapshot_dir"
trap - EXIT HUP INT TERM
manifest="$snapshot_dir/manifest.txt"
printf 'milestone snapshot: %s\n' "$manifest"
