#!/bin/sh
set -eu

objcopy=$1
elf=$2
epoch=$3
ovmf=$4
tmp_dir=$(mktemp -d /tmp/zero-efi-reloc.XXXXXX)
trap 'find "$tmp_dir" -mindepth 1 -delete 2>/dev/null || true; rmdir "$tmp_dir" 2>/dev/null || true' EXIT HUP INT TERM
esp="$tmp_dir/esp"
mkdir -p "$esp/efi/boot"

# ImageBase zero cannot be honored for a UEFI application because the null
# page/firmware mappings occupy that range.  A successful boot therefore
# demonstrates that firmware consumed the non-empty DIR64 relocation table;
# this is stronger than merely booting at the normal 16 MiB preferred base.
SOURCE_DATE_EPOCH=$epoch "$objcopy" \
	-j .text -j .data -j .rodata -j .dynamic -j '.rela*' -j .reloc \
	--target efi-app-x86_64 --subsystem efi-app \
	--change-addresses=0 --image-base=0 "$elf" "$esp/efi/boot/bootx64.efi"
SOURCE_DATE_EPOCH=$epoch "$objcopy" --strip-all "$esp/efi/boot/bootx64.efi"

ZERO_ALLOW_TEST_ARTIFACT=1 python3 scripts/check-release-artifacts.py "$elf" \
	"$esp/efi/boot/bootx64.efi" "$epoch" 0
sh scripts/run-qemu-integration.sh "$ovmf" "$esp"
