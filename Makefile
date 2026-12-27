# SPDX-License-Identifier: GPL-3.0-or-later
CC ?= cc
PROFILE ?= portable
BASE = -std=c11 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -ffreestanding -fno-builtin -fno-stack-protector -fno-tree-loop-distribute-patterns -mno-red-zone -mgeneral-regs-only -fcf-protection=none -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -I Libraries/include
SRC = native/filesystems/bfs/bfs.c
OUT = build/BFS.so
LINK = -shared -nostdlib -Wl,-Bsymbolic,-z,defs,-z,noexecstack,-z,relro,-z,now,-z,nopack-relative-relocs,-z,max-page-size=4096
ifeq ($(PROFILE),aggressive)
OPT = -O3 -march=native -flto
PGO = $(CURDIR)/build/pgo
EXTRA = build/test_bfs
else
OPT = -O2 -march=x86-64 -mtune=generic
endif
.PHONY: all check clean
all: $(OUT)
$(OUT): $(SRC) $(EXTRA)
	mkdir -p build
ifeq ($(PROFILE),aggressive)
	mkdir -p $(PGO)
	$(CC) $(BASE) $(OPT) -shared -fprofile-generate=$(PGO) -o $@ $(SRC)
	build/test_bfs ./$(OUT)
	$(CC) $(BASE) $(OPT) -mgeneral-regs-only $(LINK) -fprofile-use=$(PGO) -fprofile-correction -Werror=missing-profile -o $@ $(SRC)
else
	$(CC) $(BASE) $(OPT) -mgeneral-regs-only $(LINK) -o $@ $(SRC)
endif
build/test_bfs: tests/test_bfs.c
	mkdir -p build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -I Libraries/include -o $@ $< -ldl
build/qualify_bfs: tests/qualify_bfs.c
	mkdir -p build
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -I Libraries/include -o $@ $< -ldl -pthread
check: $(OUT) build/test_bfs build/qualify_bfs
ifeq ($(findstring -fsanitize=,$(CFLAGS)),)
	bash tests/check-single-driver.sh build/BFS.so
endif
	test "$$(nm -D --defined-only $(OUT) | awk '{print $$3}')" = infiltrator_filesystem_api_v2
	test -z "$$(nm -D --undefined-only $(OUT))"
	! readelf -d $(OUT) | grep -q NEEDED
	build/qualify_bfs ./$(OUT)
	build/test_bfs ./$(OUT)
clean:
	rm -rf build


# Instrumented test-only provider.
.PHONY: sanitize
sanitize:
	mkdir -p build/sanitize
	$(CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fPIC -fvisibility=hidden -fno-omit-frame-pointer -fsanitize=address,undefined -I Libraries/include -shared -o build/sanitize/BFS.so $(SRC)
	$(CC) -std=c11 -Wall -Wextra -Werror -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -I Libraries/include -o build/sanitize/qualify_bfs tests/qualify_bfs.c -ldl -pthread
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/sanitize/qualify_bfs ./build/sanitize/BFS.so

.PHONY: stress concurrent
stress: $(OUT) build/qualify_bfs
	build/qualify_bfs ./$(OUT) --stress
concurrent: $(OUT) build/qualify_bfs
	build/qualify_bfs ./$(OUT) --concurrent
