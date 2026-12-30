# pathwire

A scientific earth dollhouse: a whole earth, ray traced, with things of exact size standing on it.

![Washington](doc/washington.jpg)

It is one world the size of the real one. You can look at all of it, or at the 32nds on a one foot steel ruler lying in a field near Jamestown, and zoom between the two without a seam.

| | |
|---|---|
| ![The shipyard to DC](doc/route.jpg) | ![The shipyard](doc/shipyard.jpg) |
| ![Standard objects](doc/yard.jpg) | ![A steel ruler](doc/ruler.jpg) |

## Run it

    apt install gcc make pkg-config libgmp-dev zlib1g-dev libxcb1-dev libxcb-shm0-dev libvulkan-dev glslang-tools
    make
    ./pathwire

`make check` tests the numbers and the commands. The Makefile has the package names for Arch and Fedora.

The graphics card draws it, by tracing rays, if it can (Vulkan 1.2 with ray queries: an RTX card, an RX 6000 or an Arc, or newer). If it cannot, or Vulkan was not there to build with, the processor draws a plainer picture. `--soft` asks for that one.

    ./pathwire WORLD.cfg                         start in another world
    ./pathwire --shot a.png 1920x1080 --exec "goto shipyard 2km 20 65"      a picture, no window needed
    ./pathwire --batch --exec "dist shipyard us_capitol"                    just answers

## Get about

Everything glides. It starts and stops softly, a drag coasts on after you let go, and the speed fits your height: a crawl beside a ruler, a continent a second from space. Going to a place is a flight there. You can go right round the earth in any direction, over the poles too.

| | |
|---|---|
| wheel | nearer and farther, to and from what is under the cursor |
| left drag, right drag | slide the earth, turn round |
| w a s d or the arrows | glide; hold shift to go faster |
| q e, r v | turn, tilt |
| space c | up, down |
| **f** | fly: be somewhere and look out. w goes where you look, drag to look. f again to stop |
| 1 2 3 4 5 0 | fly to the yard, the shipyard, Williamsburg, Washington, Virginia, the whole earth |
| shift + left drag | slide what is selected |
| , . n | sun back and on a quarter hour, sun as it is now |
| m m | measure between two places |
| click, tab | select |
| \` (under escape) | the console |

`walk` puts you on foot, eyes 1.7 m up. `set speed 2` goes faster, `set glide 2` is softer and `set glide 0` is not at all.

While you move, sharpness gives way to speed if the machine needs it, and comes back when you stop. `set fast 0` never lets it.

## The picture

Every pixel is a ray sent out to see what it meets, a second one to the sun, and a third off whatever it met to find the light that comes from everywhere else. Shadows, the shade under a bus, a reflection in its windows and the colour of the sky are all that same light. Nothing is painted in to look like them.

* The air is the real one: how much of it there is at each height, and what it does to each colour. The blue, the haze and the sunset come out of that.
* Trees near you stand one by one, each with its own leaves. Further off a wood is a surface with the height of its trees.
* One ray a pixel is grainy, so each frame builds on the ones before it. Stop, and it goes on adding rays until the picture is still.

`set shadow 0`, `set trees 0` and `set air 0` take those away, and `set fullbright 1` all the light.

## The console

Everything is a command. Keys and the mouse only type them for you (`bind` lists which), a saved world is a list of them, and tab completes them.

    add ruler myruler lat=37.2341 lon=-76.7826 yaw=30
    copy myruler other color=red note="the one from the garage"
    move other 0 1/64in
    dist myruler other
    set other serial 43
    array other 10 0 6in
    link shipyard us_capitol "the drive"
    add billboard b1 text="James City County|founded 1634"
    sun 2026-06-21 ; sun 17:30
    save world/mine.cfg

Any `key=value` can be hung on anything; `info` shows them. A few keys mean something: `lat lon alt msl yaw pitch roll size scale color label text show clear level hide`. `help` lists the commands and `defs` the kinds of thing.

A new kind of thing is a few shapes, and copies of it all change when it does:

    def slab "paving slab, 2 x 2 ft x 2 in"
      box 0 0 0  2ft 2ft 2in concrete
    }

[world/standard.cfg](world/standard.cfg) has the standard objects and explains the shapes. [world/virginia.cfg](world/virginia.cfg) is the first world, with the one-off things.

## How exact

* Lengths are GMP rationals: 1/8 in is 127/40000 m and stays so. Places are 256 bit degrees on the WGS 84 spheroid, worked out to earth-centred metres in 256 bits. Only the distance from your eye to a thing is ever rounded to a double.
* Sea level is the spheroid itself. The real sea is up to a hundred metres off it (about 35 m around here); that is left out.
* The sun is where it would be to a few hundredths of a degree, and half a degree wide, so shadows have soft edges.

## How rough

* Heights are samples about 280 m apart over Virginia, 70 m along the way from the shipyard to DC, 30 m in James City County and round the shipyard, 10 m in the yard itself. The rest of the world is crude.
* Finer than that, the ground's texture is made up. It is there so that there is something to see, not because it is so.
* Plain buildings are outlines from the map pulled up to a height, which is often a guess.
* Landmarks are the published size overall and eyeballed in between. Definitions that say "about" are looser.

To sharpen a place, bake another box of it: see `tools/bake.py`. Whose data it is: [data/CREDITS.txt](data/CREDITS.txt).

## Where things are

    src/pw.h      every struct
    src/units.c   exact lengths          src/geo.c     the spheroid and the sun
    src/data.c    ground, roads, blocks  src/ent.c     definitions and entities
    src/render.c  the processor's picture  src/cmd.c     commands, keys, undo, save
    src/rt.c      ray tracing: Vulkan    src/world.comp  the same, on the card
    src/trees.c   where trees stand      src/con.c     console and labels
    src/main.c    the window: xcb

## Not yet

Sound (pipewire), reading the keyboard and mouse straight from hidraw, and a wasm build for the browser. Only `main.c` knows about xcb, so another screen means another `main.c`.
