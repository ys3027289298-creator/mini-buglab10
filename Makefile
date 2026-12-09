CC ?= gcc
BASE ?= -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -g -MMD
MODE ?= asan
ifeq ($(MODE),asan)
SAN := -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(MODE),tsan)
SAN := -fsanitize=thread
else
SAN :=
endif
CFLAGS := $(BASE) $(SAN)
LDFLAGS := $(SAN)

SRCS := $(wildcard src/*.c)
OBJS := $(SRCS:src/%.c=build/$(MODE)/%.o)
TESTS := $(patsubst tests/test_%.c,build/$(MODE)/test_%,$(wildcard tests/test_*.c))

all: $(TESTS)

build/$(MODE):
	mkdir -p build/$(MODE)

build/$(MODE)/%.o: src/%.c | build/$(MODE)
	$(CC) $(CFLAGS) -c $< -o $@

build/$(MODE)/test_%: tests/test_%.c $(OBJS) | build/$(MODE)
	$(CC) $(CFLAGS) $< $(OBJS) $(LDFLAGS) -lpthread -o $@

run: all
	@for t in $(TESTS); do echo "== $$t"; ./$$t; echo "exit=$$?"; done

clean:
	rm -rf build

-include $(wildcard build/*/*.d)

# ---- xattrlist 属性列表专项验收（题面八项硬性指标 + 60ns 闸门）----
XL_ACCEPT_SRC := tests/xattrlist_accept.c
XL_ACCEPT_BIN := build/xlattr/accept_o2
XL_CFLAGS := -O2 -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Iinclude

build/xlattr:
	mkdir -p build/xlattr

$(XL_ACCEPT_BIN): $(XL_ACCEPT_SRC) src/xattrlist.c include/xattrlist.h | build/xlattr
	$(CC) $(XL_CFLAGS) -DXL_ENFORCE_TIMING=1 $(XL_ACCEPT_SRC) src/xattrlist.c -o $@

# release -O2 全量验收：1..10000 逐档 oracle、1..64 长度档、fuzz、60ns 闸门
xattr-accept: $(XL_ACCEPT_BIN)
	./$(XL_ACCEPT_BIN)

# ASan+UBSan 验收（fast 规模；计时闸门在消毒构建下自动跳过）
xattr-accept-asan:
	mkdir -p build/xlattr
	$(CC) -O1 -g -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Iinclude \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		$(XL_ACCEPT_SRC) src/xattrlist.c -o build/xlattr/accept_asan
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 XL_ACCEPT_FAST=1 ./build/xlattr/accept_asan

# 全模式证据流水线：默认 ASan 自检 + O2 严格闸门 + O0 功能 + ASan 验收 + make run
xattr-verify:
	bash scripts/verify_xattrlist.sh

.PHONY: all run clean xattr-accept xattr-accept-asan xattr-verify
