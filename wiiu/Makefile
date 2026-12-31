# Runs inside the devkitpro/devkitppc container: make -C wiiu
APP_NAME      := A64 port tests
APP_SHORTNAME := a64tests
APP_AUTHOR    := homebrew
include $(DEVKITPRO)/wut/share/wut_rules

O       := ../build/wiiu
CFLAGS  := -std=gnu11 -O2 -Wall -Wno-unused-label -Wno-misleading-indentation -ffp-contract=off -fno-tree-vectorize -ffunction-sections $(MACHDEP) \
           -D__WIIU__ -D__WUT__ $(EXTRA) -I../runtime -I../bench -I$(WUT_ROOT)/include -I$(PORTLIBS_PATH)/ppc/include
LDFLAGS := $(MACHDEP) $(RPXSPECS) -Wl,--gc-sections
LIBPATHS := -L$(WUT_ROOT)/lib -L$(PORTLIBS_PATH)/ppc/lib
LIBS    := -lz -lwut -lm
RUNTIME := guest.o imports.o libc_text.o libc_file.o libc_sys.o libz.o threads.o
BENCH   := $(addprefix $(O)/,main.o kernels.o kernels_a64.o $(RUNTIME))
LIBC    := $(addprefix $(O)/,libc.o libc_a64.o $(RUNTIME))
LD      := $(CC)
VPATH   := .:../runtime:../bench:../build:../build/libc

.DEFAULT_GOAL := both
both: ../build/a64bench.wuhb ../build/a64libc.wuhb
$(O)/%.o: %.c ../runtime/guest.h ../runtime/host.h ../bench/kernels.h
	@mkdir -p $(O)
	$(CC) $(CFLAGS) -c $< -o $@
../build/a64bench.elf: OFILES = $(BENCH)
../build/a64bench.elf: $(BENCH)
../build/a64libc.elf: OFILES = $(LIBC)
../build/a64libc.elf: $(LIBC)
$(O)/libc.o: ../build/libc/expected.txt
.SECONDARY:
