#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
	printf 'usage: %s GATE_RECEIPT EXPECTED_NONCE\n' "$0" >&2
	exit 2
fi

receipt=$1
expected_nonce=$2
case $receipt in
	*/zero-milestone-receipt.*/receipt) ;;
	*) printf 'milestone snapshot: invalid Gate receipt path\n' >&2; exit 1 ;;
esac
cleanup_receipt() {
	rm -f "$receipt"
}
trap cleanup_receipt 0 HUP INT TERM

if [ ! -f "$receipt" ]; then
	printf 'milestone snapshot: missing Gate receipt: %s\n' "$receipt" >&2
	exit 1
fi

format= git_commit= git_tree= nonce= qemu_accel= qemu_artifact_kind=
qemu_integration_profile= qemu_integration_tests_per_iteration=
device_v1_regression_included=
archived_artifact_kind= archived_artifact_qemu_tested= gate_profile=
elf_path= elf_sha256= efi_path= efi_sha256= build_triple=
production_smoke_sha256= production_init_profile=
production_init_path= production_init_sha256=
source_date_epoch= compiler= objcopy= qemu= ovmf_path= ovmf_sha256=
seen_keys=
while IFS= read -r line || [ -n "$line" ]; do
	case $line in
		*=*) key=${line%%=*}; value=${line#*=} ;;
		*) printf 'milestone snapshot: malformed Gate receipt\n' >&2; exit 1 ;;
	esac
	case " $seen_keys " in
		*" $key "*) printf 'milestone snapshot: duplicate receipt key: %s\n' "$key" >&2; exit 1 ;;
	esac
	case $key in
		format) format=$value ;;
		git_commit) git_commit=$value ;;
		git_tree) git_tree=$value ;;
		nonce) nonce=$value ;;
		qemu_accel) qemu_accel=$value ;;
		qemu_artifact_kind) qemu_artifact_kind=$value ;;
		qemu_integration_profile) qemu_integration_profile=$value ;;
		qemu_integration_tests_per_iteration) qemu_integration_tests_per_iteration=$value ;;
		device_v1_regression_included) device_v1_regression_included=$value ;;
		archived_artifact_kind) archived_artifact_kind=$value ;;
		archived_artifact_qemu_tested) archived_artifact_qemu_tested=$value ;;
		production_smoke_sha256) production_smoke_sha256=$value ;;
		production_init_profile) production_init_profile=$value ;;
		gate_profile) gate_profile=$value ;;
		elf_path) elf_path=$value ;;
		elf_sha256) elf_sha256=$value ;;
		efi_path) efi_path=$value ;;
		efi_sha256) efi_sha256=$value ;;
		production_init_path) production_init_path=$value ;;
		production_init_sha256) production_init_sha256=$value ;;
		build_triple) build_triple=$value ;;
		source_date_epoch) source_date_epoch=$value ;;
		compiler) compiler=$value ;;
		objcopy) objcopy=$value ;;
		qemu) qemu=$value ;;
		ovmf_path) ovmf_path=$value ;;
		ovmf_sha256) ovmf_sha256=$value ;;
		*) printf 'milestone snapshot: unknown receipt key: %s\n' "$key" >&2; exit 1 ;;
	esac
	seen_keys="$seen_keys $key"
done < "$receipt"

for required in format git_commit git_tree nonce qemu_accel qemu_artifact_kind \
	archived_artifact_kind archived_artifact_qemu_tested gate_profile \
	qemu_integration_profile qemu_integration_tests_per_iteration \
	device_v1_regression_included \
	production_smoke_sha256 production_init_profile \
	elf_path elf_sha256 efi_path efi_sha256 \
	production_init_path production_init_sha256 build_triple source_date_epoch \
	compiler objcopy qemu ovmf_path ovmf_sha256; do
	case " $seen_keys " in
		*" $required "*) ;;
		*) printf 'milestone snapshot: missing receipt key: %s\n' "$required" >&2; exit 1 ;;
	esac
done

case $nonce in
	*[!0123456789abcdef]*|'') printf 'milestone snapshot: invalid receipt nonce\n' >&2; exit 1 ;;
esac
case $expected_nonce in
	*[!0123456789abcdef]*|'') printf 'milestone snapshot: invalid expected nonce\n' >&2; exit 1 ;;
esac
if [ "${#nonce}" -ne 64 ] || [ "${#expected_nonce}" -ne 64 ] || \
   [ "$nonce" != "$expected_nonce" ] || \
   [ "$format" != zero-milestone-gate-receipt-v1 ] || \
   [ "$qemu_accel" != tcg ] || \
   [ "$qemu_artifact_kind" != integration-and-production-smoke ] || \
   [ "$archived_artifact_kind" != production ] || \
   [ "$archived_artifact_qemu_tested" != true ] || \
   [ "$qemu_integration_profile" != active+phase6-waitset+phase6-call ] || \
   [ "$qemu_integration_tests_per_iteration" != 54+6+2 ] || \
   [ "$device_v1_regression_included" != false ] || \
   [ "$production_init_profile" != generic ] || \
   [ "$production_smoke_sha256" != "$efi_sha256" ] || [ -z "$gate_profile" ]; then
	printf 'milestone snapshot: invalid Gate receipt metadata\n' >&2
	exit 1
fi

authoritative_gate_profile='registry-backend-host-gcc-clang,registry-actor-host-gcc-clang,supervisor-backend-host-gcc-clang,build-matrix,active-integration-artifacts-release-gcc-clang,active-release-guest-16,clang-active-release-2,active-interleaving-10,phase6-waitset-release-10,phase6-call-release-10,ahci-injection,phase4-fault-gate,efi-relocation-gcc,efi-relocation-clang,xapic-fallback,fatal-stop,partial-ap-fatal-stop-x2apic-and-xapic,release-topology-1-2-4-8,production-generic-static-full-commit,production-generic-smoke-exact-hash,production-q35-acceptance-smoke'
build_platform=${MILESTONE_BUILD_PLATFORM:-}
build_arch=${MILESTONE_ARCH:-}
case $build_platform in
	linux) ;;
	*) printf 'milestone snapshot: invalid authoritative build platform\n' >&2; exit 1 ;;
esac
case $build_arch in
	x86_64) ;;
	*) printf 'milestone snapshot: invalid authoritative architecture\n' >&2; exit 1 ;;
esac
expected_build_triple="$build_platform-$build_arch-git_$git_commit"
if [ "$gate_profile" != "$authoritative_gate_profile" ] || \
   [ "$build_triple" != "$expected_build_triple" ]; then
	printf 'milestone snapshot: Gate profile/build triple is not authoritative\n' >&2
	exit 1
fi

commit=$(git rev-parse HEAD)
tree=$(git rev-parse HEAD^{tree})
if [ "$git_commit" != "$commit" ] || [ "$git_tree" != "$tree" ]; then
	printf 'milestone snapshot: commit/tree does not match Gate receipt\n' >&2
	exit 1
fi
sh scripts/check-clean-tree.sh
if [ ! -f "$elf_path" ] || [ ! -f "$efi_path" ] || \
   [ ! -f "$production_init_path" ] || [ ! -f "$ovmf_path" ]; then
	printf 'milestone snapshot: receipt artifact is missing\n' >&2
	exit 1
fi
if [ "$(sha256sum "$elf_path" | awk '{print $1}')" != "$elf_sha256" ] || \
   [ "$(sha256sum "$efi_path" | awk '{print $1}')" != "$efi_sha256" ] || \
   [ "$(sha256sum "$production_init_path" | awk '{print $1}')" != "$production_init_sha256" ] || \
   [ "$(sha256sum "$ovmf_path" | awk '{print $1}')" != "$ovmf_sha256" ]; then
	printf 'milestone snapshot: receipt artifact hash mismatch\n' >&2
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
cleanup_all() {
	find "$staging_dir" -mindepth 1 -delete 2>/dev/null || true
	rmdir "$staging_dir" 2>/dev/null || true
	cleanup_receipt
}
trap cleanup_all 0 HUP INT TERM
cp "$elf_path" "$efi_path" "$staging_dir/"
cmp "$elf_path" "$staging_dir/libzero.so"
cmp "$efi_path" "$staging_dir/zero.efi"
if [ "$(sha256sum "$staging_dir/libzero.so" | awk '{print $1}')" != "$elf_sha256" ] || \
   [ "$(sha256sum "$staging_dir/zero.efi" | awk '{print $1}')" != "$efi_sha256" ]; then
	printf 'milestone snapshot: staged artifact hash mismatch\n' >&2
	exit 1
fi
python3 scripts/check-release-artifacts.py production "$staging_dir/libzero.so" \
	"$staging_dir/zero.efi" "$source_date_epoch" 0x1000000 \
	"$production_init_path" "$production_init_profile"
manifest="$staging_dir/manifest.txt"

{
	printf 'format=zero-milestone-snapshot-v1\n'
	printf 'scope=validated-software-qemu-q35-ovmf\n'
	printf 'formal_hardware_release=false\n'
	printf 'gate_receipt_format=%s\n' "$format"
	printf 'gate_nonce=%s\n' "$nonce"
	printf 'qemu_accel=%s\n' "$qemu_accel"
	printf 'qemu_artifact_kind=%s\n' "$qemu_artifact_kind"
	printf 'archived_artifact_kind=%s\n' "$archived_artifact_kind"
	printf 'archived_artifact_qemu_tested=%s\n' "$archived_artifact_qemu_tested"
	printf 'production_smoke_sha256=%s\n' "$production_smoke_sha256"
	printf 'production_init_profile=%s\n' "$production_init_profile"
	printf 'gate_profile=%s\n' "$gate_profile"
	printf 'git_commit=%s\n' "$git_commit"
	printf 'git_tree=%s\n' "$git_tree"
	printf 'build_triple=%s\n' "$build_triple"
	printf 'source_date_epoch=%s\n' "$source_date_epoch"
	printf 'compiler=%s\n' "$compiler"
	printf 'objcopy=%s\n' "$objcopy"
	printf 'qemu=%s\n' "$qemu"
	printf 'ovmf_sha256=%s\n' "$ovmf_sha256"
	printf 'elf_build_id=%s\n' "$(readelf -n "$staging_dir/libzero.so" | awk '/Build ID:/ {print $3; exit}')"
	printf 'elf_sha256=%s\n' "$elf_sha256"
	printf 'efi_sha256=%s\n' "$efi_sha256"
	printf 'production_init_sha256=%s\n' "$production_init_sha256"
} > "$manifest"
mv "$staging_dir" "$snapshot_dir"
trap cleanup_receipt 0 HUP INT TERM
manifest="$snapshot_dir/manifest.txt"
printf 'milestone snapshot: %s\n' "$manifest"
