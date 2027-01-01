#!/bin/sh
# 用替身 provider 在 QEMU 里跑通"链式启动 + LoadFile2 取 bundle"。
#
#   tools/dev/pxe_provider/run.sh [build-profile]
#   PXE_PROVIDER_DEBUG=1 tools/dev/pxe_provider/run.sh
#
# 默认 build profile 是 production-vtd-deny-all。脚本会：
#   1. 确保内核镜像已构建（scaffold build）
#   2. 编译 provider，按 efi-app 转换
#   3. 拼 ESP：BOOTX64.EFI=provider、ZERO.EFI=kernel、ROOT.BND=bundle
#   4. 起 QEMU，串口写到 /tmp/pxe-provider-serial.log，最后打印关键行
set -eu

cd "$(dirname "$0")/../../.."
profile="${1:-production-vtd-deny-all}"
esp="${PXE_ESP_DIR:-/tmp/pxe-provider-esp}"
serial="${PXE_SERIAL_LOG:-/tmp/pxe-provider-serial.log}"

./scaffold build "$profile" >/dev/null

kernel="output/obj/debug/x86_64-gcc-production-generic-vtd-deny-all/zero.efi"
[ -f "$kernel" ] || kernel="$(find output/obj -path '*-gcc-*vtd-deny-all*/zero.efi' -print -quit)"
[ -f "$kernel" ] || { echo "找不到 zero.efi"; exit 1; }
# bundle 必须是 acceptance 变体：普通 profile 的 bundle 会让内核在 init 里等不到 members 而挂住
bundle="output/bundle/debug/x86_64-gcc-production-generic-acceptance-completion-vtd-deny-all/root.bnd"
[ -f "$bundle" ] || bundle="$(find output/bundle -name root.bnd -path '*acceptance-completion*vtd-deny-all*' -print -quit)"
[ -f "$bundle" ] || { echo "找不到 ROOT.BND"; exit 1; }

debug=""
if [ -n "${PXE_PROVIDER_DEBUG:-}" ]; then
	debug="-DPXE_PROVIDER_DEBUG"
fi

# shellcheck disable=SC2086 # $debug 需要按空格展开成 0 或 1 个参数
gcc $debug -std=c23 -O2 -ffreestanding -fshort-wchar -fno-stack-protector \
	-mno-red-zone -fPIC -nostdlib -nostartfiles -shared \
	-Wl,-Tsrc/arch/x86_64/linker.ld,-Bsymbolic,-Bstatic,-gc-sections \
	-Wl,--build-id=sha1,--defsym=_start=efi_main \
	-Iinclude -include include/base.h \
	-o /tmp/pxe_provider.so tools/dev/pxe_provider/pxe_provider.c
objcopy -j .text -j .data -j .bss -j .rodata -j .dynamic -j '.rela*' -j .reloc \
	--target efi-app-x86_64 --subsystem efi-app \
	--change-addresses=0x1000000 --image-base=0x1000000 \
	/tmp/pxe_provider.so /tmp/pxe_provider.efi
objcopy --strip-all /tmp/pxe_provider.efi

rm -rf "$esp"
mkdir -p "$esp/EFI/BOOT"
cp /tmp/pxe_provider.efi "$esp/EFI/BOOT/BOOTX64.EFI"
cp "$kernel" "$esp/ZERO.EFI"
cp "$bundle" "$esp/ROOT.BND"

rm -f "$serial"
timeout 120 qemu-system-x86_64 \
	-drive if=pflash,format=raw,unit=0,readonly=on,file=output/scaffold-inputs/ovmf/OVMF_CODE_4M.fd \
	-drive "file=fat:rw:$esp,format=raw" \
	-device intel-iommu,aw-bits=39,intremap=off,caching-mode=off,device-iotlb=off \
	-machine q35,accel=tcg -vga std -net none -smp 2 \
	-display none -monitor none -no-reboot -cpu "max,-x2apic" \
	-chardev "file,id=s0,path=$serial" -serial chardev:s0 >/dev/null 2>&1 || true

tr -d '\r' < "$serial" | grep -oE "kind=[a-z]+|reason=[a-z-]+|panic: .{0,60}|root-main-thread-exit" | head -5
echo "serial: $serial"
