# pathwire: needs a C compiler, libgmp, zlib, libxcb and libxcb-shm.
#   Debian/Ubuntu  apt install gcc make pkg-config libgmp-dev zlib1g-dev libxcb1-dev libxcb-shm0-dev
#   Arch           pacman -S gcc make pkgconf gmp zlib libxcb
#   Fedora         dnf install gcc make pkgconf gmp-devel zlib-devel libxcb-devel
CC ?= cc
CFLAGS ?= -O3 -march=native
FLAGS = -std=gnu11 -fno-math-errno -Wall -Wextra -Wno-format-truncation -Wno-misleading-indentation $$(pkg-config --cflags xcb xcb-shm)
LIBS = $$(pkg-config --libs xcb xcb-shm) -lgmp -lz -lm -lpthread
OBJ = main.o cmd.o con.o render.o ent.o touch.o keep.o data.o geo.o units.o png.o

pathwire: $(OBJ:%=obj/%)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

obj/%.o: src/%.c src/pw.h src/font.h src/gui_font.h src/letters.h src/keys.h
	@mkdir -p obj
	$(CC) $(CFLAGS) $(FLAGS) -c -o $@ $<

obj/check: tools/check.c obj/geo.o obj/units.o obj/data.o src/pw.h
	$(CC) $(CFLAGS) $(FLAGS) -Isrc -o $@ tools/check.c obj/geo.o obj/units.o obj/data.o $(LIBS)

# the numbers: lengths, the size of the earth, distances, the sun
check: obj/check pathwire
	obj/check
	tools/check.sh

clean:
	rm -rf obj pathwire

.PHONY: check clean
