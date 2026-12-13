# Userspace 构建 owner：production 外置 lane 使用独立 BUNDLE_OBJ_DIR/config。
# generic/integration 保留各自 legacy 槽，不把它们的嵌入输入带入外置 production。
#
$(PRODUCTION_INIT_START_OBJ): src/arch/$(ARCH)/bin/production_init.nasm \
		$(BUNDLE_CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) $(PRODUCTION_INIT_NASM_FLAGS) \
		-I $(dir $(NASM_SYSCALL_INC)) -f elf64 -o $@ $<

# 成员（member）产物：每个成员独立装配成对象，再各自 objcopy 出自己的二进制。父镜像只是把它们
# 链接进同一张映像；"成员产物就是映像里那段字节"由 scripts/check-member-artifacts.py 在构建期断言。
$(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/member/%.nasm.o: src/arch/$(ARCH)/bin/member/%.nasm \
		$(MEMBER_INCS) $(BUNDLE_CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) $(PRODUCTION_INIT_NASM_FLAGS) \
		-I $(dir $(NASM_SYSCALL_INC)) -I src/arch/$(ARCH)/bin/member \
		-f elf64 -o $@ $<

$(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/member/%.bin: \
		$(BUNDLE_OBJ_DIR)/src/arch/$(ARCH)/bin/member/%.nasm.o
	@echo "  USER-MEMBER $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary --only-section=.text.production_member_$* $< $@

# User-space image objects are compiled with PRODUCTION_INIT_CFLAGS (freestanding,
# no-pic, small model) rather than the kernel CFLAGS.  The source path is embedded
# in the object path, and every userspace source now lives under user/ (user/init,
# user/runtime, user/service, user/integration), so one prefix rule covers them all.
# Header dependencies are tracked by -MMD/-MP through DEPS (see below); no
# per-object header lists are needed.
$(BUNDLE_OBJ_DIR)/user/%.c.o: user/%.c $(BUNDLE_CONFIG_STAMP)
	@echo "  USER-CC $@"
	@mkdir -p $(dir $@)
	@$(CC) $(PRODUCTION_INIT_CFLAGS) -o $@ $<

# 生产 init 镜像与模板 root 镜像互斥地占用同一个 root image 槽
# （PRODUCTION_INIT_BIN），所以每次构建只定义其中一套规则。
ifeq ($(ROOT_TEMPLATE),1)

$(ROOT_TEMPLATE_START_OBJ): src/arch/$(ARCH)/bin/root_template.nasm \
		$(BUNDLE_CONFIG_STAMP) $(NASM_SYSCALL_INC)
	@echo "  USER-NASM $@"
	@mkdir -p $(dir $@)
	@$(NASM) $(PRODUCTION_INIT_NASM_FLAGS) \
		-I $(dir $(NASM_SYSCALL_INC)) -f elf64 -o $@ $<

$(ROOT_TEMPLATE_ELF): $(ROOT_TEMPLATE_START_OBJ) $(ROOT_TEMPLATE_C_OBJ) \
		$(PRODUCTION_INIT_RUNTIME_OBJ) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ $(ROOT_TEMPLATE_START_OBJ) \
		$(ROOT_TEMPLATE_C_OBJ) $(PRODUCTION_INIT_RUNTIME_OBJ)

# 这里刻意不调用 scripts/check-production-init.py：那个 gate 断言的是
# production init 自己的职责（registry/supervisor core、profile=generic）。
# 模板 root 自己的声明就是 scaffold 的 production-root-template-smoke：能启动、能把
# 一句话写进终止自述槽位、能干净退出。这条 lane 不借用生产 gate 的结论。
$(ROOT_TEMPLATE_BIN): $(ROOT_TEMPLATE_ELF)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@

else

$(PRODUCTION_INIT_ELF): $(PRODUCTION_INIT_START_OBJ) $(PRODUCTION_INIT_C_OBJ) \
		$(PRODUCTION_INIT_USER_OBJS) $(USERSPACE_SERVICE_OBJS) \
		$(MEMBER_OBJS) \
		src/arch/$(ARCH)/bin/production_init.ld
	@echo "  USER-LINK $@"
	@$(LD) $(PRODUCTION_INIT_LDFLAGS) -o $@ $(PRODUCTION_INIT_START_OBJ) \
		$(PRODUCTION_INIT_C_OBJ) $(PRODUCTION_INIT_USER_OBJS) \
		$(USERSPACE_SERVICE_OBJS) $(MEMBER_OBJS)

$(PRODUCTION_INIT_BIN): $(PRODUCTION_INIT_ELF) $(MEMBER_BINS)
	@echo "  USER-BIN $@"
	@mkdir -p $(dir $@)
	@$(OBJCOPY) -O binary $< $@
	@python3 scripts/check-production-init.py $(PRODUCTION_INIT_ELF) $@ \
		$(PRODUCTION_INIT_PROFILE) $(PRODUCTION_ADAPTER_INJECT_MASK) $(if $(filter 1,$(EXTERNAL_ROOT)),external-root,)
	@python3 scripts/check-member-artifacts.py $(PRODUCTION_INIT_ELF) \
		$(foreach m,$(MEMBER_NASM_SRCS),--member \
			$(patsubst src/%.nasm,$(BUNDLE_OBJ_DIR)/src/%.nasm.o,$(m)) \
			$(patsubst src/%.nasm,$(BUNDLE_OBJ_DIR)/src/%.bin,$(m)))

endif

$(ROOT_BUNDLE): $(PRODUCTION_INIT_ELF) $(PRODUCTION_INIT_BIN) scripts/pack-root-bundle.py include/zero/abi.h
	@echo "  ROOT-BUNDLE $@"
	@python3 scripts/pack-root-bundle.py $(PRODUCTION_INIT_ELF) $@

$(BUNDLE_CONFIG_STAMP): FORCE
	@mkdir -p $(dir $@)
	@tmp="$@.$$$$.tmp"; printf '%s\n' "CC=$(CC)" "LD=$(LD)" \
		"NASM=$(NASM)" "OBJCOPY=$(OBJCOPY)" \
		"CFLAGS=$(PRODUCTION_INIT_CFLAGS)" "NASM_FLAGS=$(PRODUCTION_INIT_NASM_FLAGS)" \
		"LDFLAGS=$(PRODUCTION_INIT_LDFLAGS)" \
		"MEMBERS=$(MEMBER_NASM_SRCS)" \
		"BUNDLE_INSTRUCTIONS=$$(sha256sum mk/userspace.mk mk/bundle-config.mk)" > "$$tmp"; \
	cmp -s "$$tmp" "$@" || mv "$$tmp" "$@"; rm -f "$$tmp"

$(REGISTRY_BROKER_START_OBJ): \
		src/arch/$(ARCH)/bin/integration/registry/ring3_registry_broker.nasm \
		$(BUNDLE_CONFIG_STAMP) $(NASM_SYSCALL_INC)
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
		$(BUNDLE_CONFIG_STAMP) $(NASM_SYSCALL_INC)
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

