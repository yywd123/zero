#!/usr/bin/env python3
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text()
INIT = (ROOT / "user/init/production_init.c").read_text()
NASM = (ROOT / "src/arch/x86_64/bin/production_init.nasm").read_text()
CHECKER = (ROOT / "scripts/check-production-init.py").read_text()


for token in ("PRODUCTION_INIT_PROFILE ?= generic", "-production-$(PRODUCTION_INIT_PROFILE)",
              "PRODUCTION_ACCEPTANCE_COMPLETION ?= 0",
              "PRODUCTION_SMOKE_INJECT_MASK ?= 0",
              "ZERO_PRODUCTION_ACCEPTANCE_COMPLETION",
              "ZERO_PRODUCTION_SMOKE_INJECT_MASK",
              "ZERO_PRODUCTION_DEVICE_ACCEPTANCE", "PRODUCTION_ADAPTER_INJECT_MASK"):
    if token not in MAKEFILE:
        raise SystemExit(f"production profile source gate: missing {token}")
if INIT.count("#if ZERO_PRODUCTION_DEVICE_ACCEPTANCE") < 3:
    raise SystemExit("production profile source gate: q35 C control flow is not isolated")
if "%if ZERO_PRODUCTION_DEVICE_ACCEPTANCE" not in NASM:
    raise SystemExit("production profile source gate: q35 child payload is not isolated")
if "ZERO_PRODUCTION_ADAPTER_INJECT_MASK=0" not in MAKEFILE:
    raise SystemExit("production profile source gate: adapter injection is not default-off")
if "#if ZERO_PRODUCTION_ACCEPTANCE_COMPLETION\n\tprocess_exit(0);" not in INIT:
    raise SystemExit("production profile source gate: acceptance completion exit is not isolated")
for profile in ('"generic"', '"device-acceptance"'):
    if profile not in CHECKER:
        raise SystemExit(f"production profile source gate: checker lacks {profile}")

print("production profile source gate: shipping/acceptance and generic/q35 isolation PASS")
