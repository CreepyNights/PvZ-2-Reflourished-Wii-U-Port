# make test    translate the kernels and compare them with native code, on a big-endian PowerPC (QEMU)
# make wiiu    build/a64bench.wuhb, for the console (inside the devkitpro/devkitppc container)
GUEST := clang --target=aarch64-linux-android21 -ffreestanding -O2 -ffp-contract=off -fno-vectorize \
         -fno-slp-vectorize -fPIC -fvisibility=hidden -nostdlib -shared -fuse-ld=lld -Wl,-z,max-page-size=4096
OPT   := -std=gnu11 -O2 -ffp-contract=off -fno-tree-vectorize -Iruntime -Ibench
IMAGE := devkitpro/devkitppc

all: test wiiu

build/libkernels.so: bench/kernels.c
	@mkdir -p build
	$(GUEST) $< -o $@

build/kernels_a64.c: build/libkernels.so recomp/recomp.py recomp/neon.py
	python3 recomp/recomp.py translate --strict $< -o $@

build/test-ppc: build/kernels_a64.c runtime/guest.c runtime/imports.c runtime/guest.h bench/kernels.c bench/kernels.h bench/test.c
	powerpc-linux-gnu-gcc $(OPT) -Wall -Wextra -Wno-unused-label -Wno-misleading-indentation -static -o $@ build/kernels_a64.c runtime/guest.c runtime/imports.c bench/kernels.c bench/test.c -lm

test: build/test-ppc
	qemu-ppc $<

count: build/test-ppc
	./bench/count.sh

wiiu: build/kernels_a64.c
	docker run --rm -v $(CURDIR):/src -w /src $(IMAGE) make -C wiiu

# every check: about two minutes on four cores
check: test
	python3 bench/insn.py
	python3 bench/fuzz.py 100
	python3 bench/realworld.py

.PHONY: all test check count wiiu
