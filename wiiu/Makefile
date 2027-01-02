# Runs inside the devkitpro/devkitppc container: make -C wiiu
APP_NAME      := A64 port tests
APP_SHORTNAME := a64tests
APP_AUTHOR    := homebrew
include $(DEVKITPRO)/wut/share/wut_rules

O       := ../build/wiiu
CAFE    := ../build/cafeglsl
CFLAGS  := -std=gnu11 -O2 -Wall -Wno-unused-label -Wno-misleading-indentation -ffp-contract=off -fno-tree-vectorize -ffunction-sections $(MACHDEP) \
           -D__WIIU__ -D__WUT__ -I../runtime -I../bench -I$(CAFE)/include -I$(WUT_ROOT)/include -I$(PORTLIBS_PATH)/ppc/include
LDFLAGS := $(MACHDEP) $(RPXSPECS) -Wl,--gc-sections
LIBPATHS := -L$(CAFE)/lib -L$(WUT_ROOT)/lib -L$(PORTLIBS_PATH)/ppc/lib
LIBS    := -lz -lwut -lm
RUNTIME := guest.o imports.o libc_text.o libc_file.o libc_sys.o libz.o threads.o
BENCH   := $(addprefix $(O)/,main.o kernels.o kernels_a64.o $(RUNTIME))
LIBC    := $(addprefix $(O)/,libc.o libc_a64.o $(RUNTIME))
GAME    := $(addprefix $(O)/,game_main.o heap.o keyboard.o game_a64.o jni.o game.o mods.o pad.o gl.o shader_text.o texels.o sound.o throw.o $(RUNTIME))
LD      := $(CC)
VPATH   := .:../runtime:../bench:../build:../build/libc:../build/game

.DEFAULT_GOAL := all
all: ../build/a64bench.wuhb ../build/a64libc.wuhb ../build/a64game.wuhb
$(O)/%.o: %.c ../runtime/guest.h ../runtime/host.h ../bench/kernels.h
	@mkdir -p $(O)
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/%.o: %.cc ../runtime/guest.h ../runtime/host.h
	@mkdir -p $(O)
	$(CXX) $(subst -std=gnu11,-std=gnu++17,$(CFLAGS)) -c $< -o $@
../build/a64bench.elf: OFILES = $(BENCH)
../build/a64bench.elf: $(BENCH)
../build/a64libc.elf: OFILES = $(LIBC)
../build/a64libc.elf: $(LIBC)
$(O)/libc.o: ../build/libc/expected.txt
../build/a64game.elf: OFILES = $(GAME)
../build/a64game.elf: LIBS = -lcafeglsl -lz -lwut -lstdc++ -lm
../build/a64game.elf: $(GAME)
$(O)/gl.o: gl.h font.h ../runtime/pad.h ../runtime/gl_common.h ../runtime/shader_text.h ../runtime/texels.h
$(O)/heap.o: heap.h
$(O)/keyboard.o: keyboard.h font.h
$(O)/game_main.o: game.c gl.h heap.h keyboard.h ../runtime/game.h ../runtime/pad.h ../runtime/jni.h
	$(CC) $(CFLAGS) -c $< -o $@
$(O)/game.o $(O)/mods.o $(O)/pad.o: ../runtime/game.h ../runtime/jni.h ../runtime/pad.h ../runtime/pvz.h
	$(CC) $(CFLAGS) -c $< -o $@
.SECONDARY:
