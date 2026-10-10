# Host test library and unit test build rules.  Included by the top-level
# Makefile in the same make process; variables (HOST_TEST_*, UNITTEST_*,
# CFLAGS, LDFLAGS, BIN_OBJS) stay shared with the kernel build.
#
$(HOST_TEST_OBJ_DIR)/%.c.o: %.c $(CONFIG_STAMP)
	@echo "  HOST-CC $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -DZERO_HOST_TEST -o $@ $<

$(HOST_TEST_OBJ_DIR)/src/%.S.o: src/%.S $(CONFIG_STAMP)
	@echo "  HOST-AS $@"
	$(shell mkdir -p $(dir $@))
	@$(CC) $(CFLAGS) -DZERO_HOST_TEST $(AS_DRIVER_FLAGS) -o $@ $<

$(HOST_TEST_LIB): $(BIN_OBJS) $(HOST_TEST_OBJS)
	@echo "  HOST-LINK $@"
	@$(CC) $(LDFLAGS) -o $@ $(HOST_TEST_OBJS)

-include $(HOST_TEST_DEPS)

$(OBJ_DIR)/unittest: $(HOST_TEST_LIB) $(CONFIG_STAMP) $(UNITTEST_SRCS) \
		include/zero/experimental/device.h include/integration/smoke_supervisor.h \
		include/integration/smoke_layout.h
	@echo "  MAKE-UNITTEST $@"
	@$(CC) $(UNITTEST_CFLAGS) -o $@ $(UNITTEST_SRCS) $(UNITTEST_LDFLAGS)

run-unittest: $(OBJ_DIR)/unittest
	@echo "  UNITTEST $(abspath $(OBJ_DIR)/unittest)"
	@$(UNITTEST_DEBUGGER) ./$(OBJ_DIR)/unittest

