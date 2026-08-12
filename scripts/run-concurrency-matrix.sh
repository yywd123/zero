#!/bin/sh
set -eu

seeds=${ZERO_MATRIX_SEEDS:-"1 4660 3735928559"}
iterations=${ZERO_MATRIX_ITERATIONS:-100}
inject=${ZERO_MATRIX_INJECT:-boundary,sched-prepare,sched-commit}
timeout=${ZERO_QEMU_TIMEOUT:-}

run_case() {
	smp=$1
	cpu=$2
	seed=$3
	printf 'matrix: smp=%s cpu=%s seed=%s iterations=%s inject=%s\n' \
		"$smp" "$cpu" "$seed" "$iterations" "$inject"
	if [ -n "$timeout" ]; then
		ZERO_QEMU_SMP="$smp" ZERO_QEMU_CPU="$cpu" \
		ZERO_QEMU_TIMEOUT="$timeout" ./scaffold debug qemu-integration \
			--smp "$smp" --cpu "$cpu" --seed "$seed" --iterations "$iterations" --inject "$inject"
	else
		ZERO_QEMU_SMP="$smp" ZERO_QEMU_CPU="$cpu" ./scaffold debug qemu-integration \
			--smp "$smp" --cpu "$cpu" --seed "$seed" --iterations "$iterations" --inject "$inject"
	fi
}

for seed in $seeds; do
	run_case 1 max "$seed"
	run_case 2 max "$seed"
	run_case 4 max "$seed"
	run_case 4 max,-x2apic "$seed"
	run_case 8 max "$seed"
done
