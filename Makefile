# make test    translate the kernels and compare them with native code, on a big-endian PowerPC (QEMU)
# make wiiu    build/a64bench.wuhb, build/a64libc.wuhb and build/a64game.wuhb, for the console (inside the devkitpro/devkitppc container)
GUEST := clang --target=aarch64-linux-android21 -ffreestanding -O2 -ffp-contract=off -fno-vectorize \
         -fno-slp-vectorize -fPIC -fvisibility=hidden -nostdlib -shared -fuse-ld=lld -Wl,-z,max-page-size=4096
OPT   := -std=gnu11 -O2 -ffp-contract=off -fno-tree-vectorize -Iruntime -Ibench
IMAGE := devkitpro/devkitppc

all: test wiiu

build/libkernels.so: bench/kernels.c
	@mkdir -p build
	$(GUEST) $< -o $@

build/kernels_a64.c: build/libkernels.so recomp/recomp.py recomp/flow.py recomp/neon.py
	python3 recomp/recomp.py translate --strict $< -o $@

RUNTIME := $(addprefix runtime/,guest.c imports.c libc_text.c libc_file.c libc_sys.c libz.c threads.c)
build/test-ppc: build/kernels_a64.c $(RUNTIME) runtime/guest.h runtime/host.h bench/kernels.c bench/kernels.h bench/test.c
	powerpc-linux-gnu-gcc $(OPT) -Wall -Wextra -Wno-unused-label -Wno-misleading-indentation -DNO_ZLIB -static -o $@ build/kernels_a64.c $(RUNTIME) bench/kernels.c bench/test.c -lm

test: build/test-ppc
	qemu-ppc $<

count: build/test-ppc
	./bench/count.sh

build/libc/expected.txt: bench/libc_guest.c bench/libctest.py recomp/recomp.py recomp/flow.py recomp/neon.py
	python3 bench/libctest.py

build/game/game_a64.c: bench/game_guest.c bench/scene.c bench/gametest.py recomp/recomp.py recomp/flow.py recomp/neon.py $(wildcard runtime/*)
	python3 bench/gametest.py

build/cafeglsl/lib/libcafeglsl.a:
	python3 -c "import sys; sys.path.insert(0, 'recomp'); import build; build.cafeglsl()"

wiiu: build/kernels_a64.c build/libc/expected.txt build/game/game_a64.c build/cafeglsl/lib/libcafeglsl.a
	docker run --rm -v $(CURDIR):/src -w /src $(IMAGE) make -C wiiu

# every check: about four minutes on four cores
check: test
	python3 bench/carrytest.py
	python3 bench/insn.py
	python3 bench/blind.py
	python3 bench/fuzz.py 100
	python3 bench/realworld.py
	python3 bench/libctest.py
	python3 bench/throwtest.py
	python3 bench/jnitest.py
	python3 bench/gametest.py

.PHONY: all test check count wiiu
