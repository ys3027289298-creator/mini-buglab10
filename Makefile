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

# inodetable 八项指标验收（越界必失败 / 取自己的长度 / 只读 / 重复一致 /
# 25ns / 1M 随机零越界 / 32..1,000,000 容量档 / 逐号穷尽）。
# 性能与全量压测用优化构建；消毒构建见 accept-asan。
ACCEPT_SRC := tests/inodetable_accept.c
ACCEPT_BIN := build/release/inodetable_accept
ACCEPT_CFLAGS := -O3 -std=c11 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Iinclude

build/release:
	mkdir -p build/release

$(ACCEPT_BIN): $(ACCEPT_SRC) src/inodetable.c include/inodetable.h | build/release
	$(CC) $(ACCEPT_CFLAGS) $(ACCEPT_SRC) src/inodetable.c -o $@

accept: $(ACCEPT_BIN)
	./$(ACCEPT_BIN)

# ASan+UBSan 全量验收（1M 随机号与全部容量档都在消毒下执行；
# 25ns 闸门在插桩构建中自动跳过，以 release 结果为准）。
accept-asan:
	mkdir -p build/asan-accept
	$(CC) -O1 -g -std=c11 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -Iinclude \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		$(ACCEPT_SRC) src/inodetable.c -o build/asan-accept/inodetable_accept
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 ./build/asan-accept/inodetable_accept

clean:
	rm -rf build

-include $(wildcard build/*/*.d)

.PHONY: all run clean accept accept-asan
