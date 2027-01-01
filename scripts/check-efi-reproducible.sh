#!/bin/sh
set -eu

objcopy=$1
elf=$2
efi=$3
epoch=$4
# Kernel artifact 不再嵌入 root 映像：任何构建（production/integration）都只由
# Kernel-owned section 组成，没有 .production_init 转换列表。
tmp_dir=$(mktemp -d /tmp/zero-efi-repro.XXXXXX)
trap 'find "$tmp_dir" -mindepth 1 -delete 2>/dev/null || true; rmdir "$tmp_dir" 2>/dev/null || true' EXIT HUP INT TERM

convert() {
	out=$1
	SOURCE_DATE_EPOCH=$epoch "$objcopy" \
		-j .text -j .data -j .bss -j .rodata -j .note.gnu.build-id \
		-j .dynamic -j .rela* -j .reloc \
		--target efi-app-x86_64 --subsystem efi-app \
		--change-addresses=0x1000000 --image-base=0x1000000 \
		"$elf" "$out"
	SOURCE_DATE_EPOCH=$epoch "$objcopy" --strip-all "$out"
}

convert "$tmp_dir/a.efi"
convert "$tmp_dir/b.efi"
cmp "$tmp_dir/a.efi" "$tmp_dir/b.efi"
cmp "$tmp_dir/a.efi" "$efi"
printf 'EFI reproducibility gate: identical conversion hash %s\n' \
	"$(sha256sum "$tmp_dir/a.efi" | awk '{print $1}')"
