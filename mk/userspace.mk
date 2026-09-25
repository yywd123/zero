# User-space image build rules (production_init, ring3_registry_broker,
# ring3_smoke_supervisor).  Included by the top-level Makefile in the same
# make process so variables (OBJ_DIR, CONFIG_STAMP, PRODUCTION_INIT_*) stay
# shared with the kernel build and the Scaffold-generated build.mk.
#
$(PRODUCTION_INIT_START_OBJ): src/arch/$(ARCH)/bin/production_init.nasm \
		$(CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) $(PRODUCTION_INIT_NASM_FLAGS) \
		-I $(dir $(NASM_SYSCALL_INC)) -f elf64 -o $@ $<

# User-space image objects are compiled with PRODUCTION_INIT_CFLAGS (freestanding,
# no-pic, small model) rather than the kernel CFLAGS.  The source path is embedded
# in the object path, so the three prefix rules below cover every user object:
# user/init, user/runtime, user/service, src/service, src/integration/user.
# Header dependencies are tracked by -MMD/-MP through DEPS (see below); no
# per-object header lists are needed.
$(OBJ_DIR)/user/%.c.o: user/%.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(OBJ_DIR)/src/service/%.c.o: src/service/%.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(OBJ_DIR)/src/integration/user/%.c.o: src/integration/user/%.c $(CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

$(PRODUCTION_INIT_ELF): $(PRODUCTION_INIT_START_OBJ) $(PRODUCTION_INIT_C_OBJ) \
		$(PRODUCTION_INIT_USER_OBJS) $(USERSPACE_SERVICE_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ $(PRODUCTION_INIT_START_OBJ) \
		$(PRODUCTION_INIT_C_OBJ) $(PRODUCTION_INIT_USER_OBJS) \
		$(USERSPACE_SERVICE_OBJS)

$(PRODUCTION_INIT_BIN): $(PRODUCTION_INIT_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@
	@python3 scripts/check-production-init.py $(PRODUCTION_INIT_ELF) $@ \
		$(PRODUCTION_INIT_PROFILE) $(PRODUCTION_ADAPTER_INJECT_MASK)

$(REGISTRY_BROKER_START_OBJ): \
		src/arch/$(ARCH)/bin/integration/registry/ring3_registry_broker.nasm \
		$(CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -I $(dir $(NASM_SYSCALL_INC)) -f elf64 -o $@ $<

$(REGISTRY_BROKER_ELF): $(REGISTRY_BROKER_START_OBJ) \
		$(REGISTRY_BROKER_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(REGISTRY_BROKER_START_OBJ) $(REGISTRY_BROKER_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_REGISTRY_BACKEND_OBJ) \
		$(PRODUCTION_INIT_REGISTRY_ACTOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(USERSPACE_SERVICE_OBJS)

$(REGISTRY_BROKER_BIN): $(REGISTRY_BROKER_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

$(RING3_SMOKE_SUPERVISOR_START_OBJ): \
		src/arch/$(ARCH)/bin/integration/common/ring3_smoke_supervisor.nasm \
		$(CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) -I $(dir $(NASM_SYSCALL_INC)) -f elf64 -o $@ $<

$(RING3_SMOKE_SUPERVISOR_ELF): $(RING3_SMOKE_SUPERVISOR_START_OBJ) \
		$(RING3_SMOKE_SUPERVISOR_C_OBJ) $(RING3_SMOKE_SUPERVISOR_PLAN_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) $(PRODUCTION_INIT_SPAWN_OBJ) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ \
		$(RING3_SMOKE_SUPERVISOR_START_OBJ) \
		$(RING3_SMOKE_SUPERVISOR_C_OBJ) $(RING3_SMOKE_SUPERVISOR_PLAN_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) $(PRODUCTION_INIT_SUPERVISOR_BACKEND_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_OBJ) \
		$(PRODUCTION_INIT_SUPERVISOR_RUNTIME_OBJ) $(PRODUCTION_INIT_SPAWN_OBJ)

$(RING3_SMOKE_SUPERVISOR_BIN): $(RING3_SMOKE_SUPERVISOR_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

