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

# 块索引八项验收（删除正确性 / 十万条零残留 / 32..10M 容量档 /
# 删写交替计数 / 40ns 延迟）。性能与全量压测用优化构建。
ACCEPT_SRC := tests/blockidx_accept.c
ACCEPT_BIN := build/release/blockidx_accept
ACCEPT_CFLAGS := -O3 -std=c11 -Wall -Wextra -D_GNU_SOURCE -Iinclude

build/release:
	mkdir -p build/release

$(ACCEPT_BIN): $(ACCEPT_SRC) src/blockidx.c | build/release
	$(CC) $(ACCEPT_CFLAGS) $(ACCEPT_SRC) src/blockidx.c -o $@

accept: $(ACCEPT_BIN)
	./$(ACCEPT_BIN)

# 消毒构建下跑快速功能/差分/压测（延迟闸门在消毒构建中自动跳过）。
accept-asan:
	mkdir -p build/asan-accept
	$(CC) -O1 -g -std=c11 -Wall -Wextra -D_GNU_SOURCE -Iinclude \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		$(ACCEPT_SRC) src/blockidx.c -o build/asan-accept/blockidx_accept
	BI_ACCEPT_FAST=1 ./build/asan-accept/blockidx_accept

clean:
	rm -rf build

-include $(wildcard build/*/*.d)

.PHONY: all run clean accept accept-asan
