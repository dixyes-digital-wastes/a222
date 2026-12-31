ifeq ($(origin CC),default)
CC := gcc
endif
ARM64_CC ?= aarch64-linux-gnu-gcc
QEMU_ARM64 ?= qemu-aarch64

CFLAGS := -std=c11 -Wall -Wextra -Werror
BUILD_DIR := build

PROTO_NATIVE_BIN := $(BUILD_DIR)/test_proto
PROTO_ARM64_BIN := $(BUILD_DIR)/test_proto_arm64
PLL_NATIVE_BIN := $(BUILD_DIR)/test_pll
PLL_ARM64_BIN := $(BUILD_DIR)/test_pll_arm64
DIM_NATIVE_BIN := $(BUILD_DIR)/test_dim
DIM_ARM64_BIN := $(BUILD_DIR)/test_dim_arm64
RAS_NATIVE_BIN := $(BUILD_DIR)/test_ras
RAS_ARM64_BIN := $(BUILD_DIR)/test_ras_arm64
SELFTEST_NATIVE_BIN := $(BUILD_DIR)/test_selftest
SELFTEST_ARM64_BIN := $(BUILD_DIR)/test_selftest_arm64

.PHONY: all test test-arm64 clean

all: test

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(PROTO_NATIVE_BIN): test_proto.c test_framework.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I../a222 -I../include -o $@ test_proto.c

$(PLL_NATIVE_BIN): test_pll.c test_framework.h ../a222pll/a222pll_logic.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I../a222pll -o $@ test_pll.c

$(DIM_NATIVE_BIN): test_dim.c test_framework.h ../a222/dim.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I../a222 -I../include -o $@ test_dim.c

$(RAS_NATIVE_BIN): test_ras.c test_framework.h ../a222/ras_decode.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I../a222 -I../include -o $@ test_ras.c

$(SELFTEST_NATIVE_BIN): test_selftest.c test_framework.h ../a222/selftest_logic.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I../a222 -o $@ test_selftest.c

test: $(PROTO_NATIVE_BIN) $(PLL_NATIVE_BIN) $(DIM_NATIVE_BIN) $(RAS_NATIVE_BIN) $(SELFTEST_NATIVE_BIN)
	./$(PROTO_NATIVE_BIN)
	./$(PLL_NATIVE_BIN)
	./$(DIM_NATIVE_BIN)
	./$(RAS_NATIVE_BIN)
	./$(SELFTEST_NATIVE_BIN)

$(PROTO_ARM64_BIN): test_proto.c test_framework.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(ARM64_CC) $(CFLAGS) -I../a222 -I../include -static -o $@ test_proto.c

$(PLL_ARM64_BIN): test_pll.c test_framework.h ../a222pll/a222pll_logic.h | $(BUILD_DIR)
	$(ARM64_CC) $(CFLAGS) -I../a222pll -static -o $@ test_pll.c

$(DIM_ARM64_BIN): test_dim.c test_framework.h ../a222/dim.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(ARM64_CC) $(CFLAGS) -I../a222 -I../include -static -o $@ test_dim.c

$(RAS_ARM64_BIN): test_ras.c test_framework.h ../a222/ras_decode.h ../a222/a222_proto.h ../include/a222_sfp.h | $(BUILD_DIR)
	$(ARM64_CC) $(CFLAGS) -I../a222 -I../include -static -o $@ test_ras.c

$(SELFTEST_ARM64_BIN): test_selftest.c test_framework.h ../a222/selftest_logic.h | $(BUILD_DIR)
	$(ARM64_CC) $(CFLAGS) -I../a222 -static -o $@ test_selftest.c

test-arm64: $(PROTO_ARM64_BIN) $(PLL_ARM64_BIN) $(DIM_ARM64_BIN) $(RAS_ARM64_BIN) $(SELFTEST_ARM64_BIN)
	$(QEMU_ARM64) ./$(PROTO_ARM64_BIN)
	$(QEMU_ARM64) ./$(PLL_ARM64_BIN)
	$(QEMU_ARM64) ./$(DIM_ARM64_BIN)
	$(QEMU_ARM64) ./$(RAS_ARM64_BIN)
	$(QEMU_ARM64) ./$(SELFTEST_ARM64_BIN)

clean:
	rm -rf $(BUILD_DIR)
