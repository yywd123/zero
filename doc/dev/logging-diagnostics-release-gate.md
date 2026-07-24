# Logging / diagnostics Phase 2 release gate

Status: implementation and normal/fault-injection validation complete; dedicated
SMP panic-stop validation remains assigned to the CPU/interrupt release gate.

## Closed release blockers

- Console publication is bounded to `CONSOLE_SNAPSHOT_CAPACITY`, rejects duplicate
  registration, and unregister first unlinks the object before draining all active
  logging pins. A caller may free a dynamic console only after unregister returns.
- `printk()` and `log_flush()` no longer invoke console callbacks while holding the
  log-ring or console-registry IRQ spinlocks. Full-ring replay takes a short locked
  snapshot into a dedicated static buffer and performs device I/O afterwards.
- The early serial batch callback shares one finite polling budget across the whole
  record. A stuck UART therefore drops the remainder instead of multiplying the
  timeout by every byte. The in-memory ring remains the authoritative record.
- Panic output remains independent of the normal log and console locks. After the
  emergency record, panic invokes the architecture best-effort remote-CPU stop path
  before debug-exit/halt.
- nanoprintf writeback (`%n`) is disabled. No user pointer or user-controlled string
  is used as a format string. The integration-only debug-write syscall copies at
  most 127 bytes at a time and supplies its own terminator before `%s` formatting.

## Required invariants

1. Console callbacks must not call `console_unregister()` on their own console.
2. Console objects must remain allocated until `console_unregister()` returns.
3. Console callbacks are best-effort and bounded; the log ring, not a console, owns
   diagnostic persistence.
4. `printk()` format strings are kernel-controlled literals. External byte strings
   use `%s` only after bounded copy plus termination, or `%.*s` with a validated
   length.
5. Panic and fatal exception output must never acquire allocator, scheduler, normal
   logging, or console-registry locks.

## Verification gate

- [x] Debug GCC build.
- [x] Release GCC build.
- [x] Host unit test: `%n` cannot modify its argument; precision-bounded `%s` does
      not scan beyond the supplied field.
- [x] QEMU integration: duplicate console registration is rejected, unregister
      drains active writers, and a retired console receives no later records.
- [x] SMP QEMU panic test confirms best-effort remote CPU stop without recursive
      logging or lock acquisition; all three remote CPUs acknowledge the terminal
      NMI and the log contains no `fatal-stop incomplete` marker.
- [x] Four-CPU scheduler fault-injection run (`mask=7`, 10 iterations) completes
      with `failures=0` and balanced page accounting (`131/131`).
- [x] Current host unit suite passes 12/12, including bounded formatting and `%n`
      rejection coverage.
