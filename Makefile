# pathwire: needs a C compiler, libgmp, zlib, libxcb and libxcb-shm, and Vulkan and glslang for ray tracing.
# pathwire_drm needs no libxcb, but the kernel headers in /usr/include/drm, which come with every C library.
#   Debian/Ubuntu  apt install gcc make pkg-config libgmp-dev zlib1g-dev libxcb1-dev libxcb-shm0-dev libvulkan-dev glslang-tools libpipewire-0.3-dev
#   Arch           pacman -S gcc make pkgconf gmp zlib libxcb vulkan-headers vulkan-icd-loader glslang pipewire
#   Fedora         dnf install gcc make pkgconf gmp-devel zlib-devel libxcb-devel vulkan-headers vulkan-loader-devel glslang pipewire-devel
CC ?= cc
CFLAGS ?= -O3 -march=native
FLAGS = -std=gnu11 -fno-math-errno -Wall -Wextra -Wno-format-truncation -Wno-misleading-indentation
XCB = $$(pkg-config --libs xcb xcb-shm)
LIBS = -lgmp -lz -lm -lpthread
.DEFAULT_GOAL = pathwire
OBJ = main.o hid.o sound.o cmd.o con.o render.o rt.o trees.o ent.o house.o guide.o touch.o keep.o runs.o data.o geo.o units.o png.o
# ray tracing on the graphics card, when Vulkan's headers and glslangValidator are here to build it with
ifeq ($(shell pkg-config --exists vulkan && command -v glslangValidator >/dev/null && echo yes),yes)
FLAGS += -DPW_VULKAN -Iobj
LIBS += -lvulkan
SPV = obj/world_spv.h
obj/rt.o: $(SPV)
endif
# sound, when PipeWire's headers are here
ifeq ($(shell pkg-config --exists libpipewire-0.3 && echo yes),yes)
obj/sound.o: FLAGS += -DPW_PIPEWIRE $$(pkg-config --cflags libpipewire-0.3)
LIBS += $$(pkg-config --libs libpipewire-0.3)
endif
OBJ += chat.o
obj/main.o obj/rt.o: FLAGS += $$(pkg-config --cflags xcb xcb-shm)
# the same for a bare console: the kernel's own headers and no library for the screen, the keyboard or the mouse
DRM = pathwire_drm.o rt_drm.o $(filter-out main.o rt.o,$(OBJ))
SHADERS = TRACE TIME SMOOTH MIX HOLD SHOW LUTS

pathwire: $(OBJ:%=obj/%)
	$(CC) $(CFLAGS) -o $@ $^ $(XCB) $(LIBS)

pathwire_drm: $(DRM:%=obj/%)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

obj/rt_drm.o: src/rt.c src/pw.h src/font.h $(SPV)
	@mkdir -p obj
	$(CC) $(CFLAGS) $(FLAGS) -DPW_DRM -c -o $@ $<

obj/%.o: src/%.c src/pw.h src/font.h src/gui_font.h src/letters.h src/keys.h src/hid.h
	@mkdir -p obj
	$(CC) $(CFLAGS) $(FLAGS) -c -o $@ $<

obj/world_spv.h: src/world.comp
	@mkdir -p obj
	set -e; for s in $(SHADERS); do glslangValidator -V --target-env vulkan1.2 -D$$s --vn SPV_$$s -o obj/$$s.h src/world.comp >obj/$$s.log || { cat obj/$$s.log; exit 1; }; done; cat $(SHADERS:%=obj/%.h) > $@

obj/check: tools/check.c obj/geo.o obj/units.o obj/data.o obj/hid.o src/pw.h src/hid.h
	$(CC) $(CFLAGS) $(FLAGS) -Isrc -o $@ tools/check.c obj/geo.o obj/units.o obj/data.o obj/hid.o $(LIBS)

# the numbers: lengths, the size of the earth, distances, the sun
check: obj/check pathwire
	obj/check
	tools/check.sh

clean:
	rm -rf obj pathwire pathwire_drm

.PHONY: check clean
