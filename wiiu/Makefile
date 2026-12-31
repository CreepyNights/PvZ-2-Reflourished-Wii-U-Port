# Runs inside the devkitpro/devkitppc container: make -C wiiu
APP_NAME      := A64 bench
APP_SHORTNAME := a64bench
APP_AUTHOR    := homebrew
include $(DEVKITPRO)/wut/share/wut_rules

O       := ../build/wiiu
CFLAGS  := -std=gnu11 -O2 -Wall -Wno-unused-label -Wno-misleading-indentation -ffp-contract=off -fno-tree-vectorize -ffunction-sections $(MACHDEP) \
           -D__WIIU__ -D__WUT__ -I../runtime -I../bench -I$(WUT_ROOT)/include
LDFLAGS := $(MACHDEP) $(RPXSPECS) -Wl,--gc-sections
LIBPATHS := -L$(WUT_ROOT)/lib
LIBS    := -lwut -lm
OFILES  := $(addprefix $(O)/,main.o guest.o imports.o kernels.o kernels_a64.o)
LD      := $(CC)
VPATH   := .:../runtime:../bench:../build

.DEFAULT_GOAL := ../build/a64bench.wuhb
$(O)/%.o: %.c ../runtime/guest.h ../bench/kernels.h
	@mkdir -p $(O)
	$(CC) $(CFLAGS) -c $< -o $@
../build/a64bench.elf: $(OFILES)
.SECONDARY:
