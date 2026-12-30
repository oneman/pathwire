# pathwire

A scientific earth dollhouse: a whole earth, drawn in software, with things of exact size standing on it.

![Washington](doc/washington.jpg)

It is one world the size of the real one. You can look at all of it, or at the 32nds on a one foot steel ruler lying in a field near Jamestown, and zoom between the two without a seam.

| | |
|---|---|
| ![The shipyard to DC](doc/route.jpg) | ![The shipyard](doc/shipyard.jpg) |
| ![A Ford class carrier](doc/carrier.jpg) | ![On her flight deck](doc/deck.jpg) |
| ![The 1607 ships at Jamestown](doc/jamestown.jpg) | ![Aboard the Susan Constant](doc/susan_constant.jpg) |
| ![James Fort](doc/james_fort.jpg) | ![Inside James Fort](doc/fort_yard.jpg) |
| ![Standard objects](doc/yard.jpg) | ![A steel ruler](doc/ruler.jpg) |
| ![Everest, from the south](doc/everest.jpg) | ![K2](doc/k2.jpg) |

## Run it

    apt install gcc make pkg-config libgmp-dev zlib1g-dev libxcb1-dev libxcb-shm0-dev
    make
    ./pathwire

`make check` tests the numbers and the commands, and drives the interstate from the shipyard to DC and back to see that it is all there. The Makefile has the package names for Arch and Fedora.

    ./pathwire WORLD.cfg                         start in another world
    ./pathwire --shot a.png 1920x1080 --exec "goto shipyard 2km 20 65"      a picture, no window needed
    ./pathwire --batch --exec "dist shipyard us_capitol"                    just answers

## Get about

| | |
|---|---|
| wheel | zoom, to and from what is under the cursor |
| left drag, right drag | slide the earth, turn round |
| o, k | a sheet of letter paper, or of cardstock, where the cursor is |
| shift + left drag | slide what is selected |
| [ ], x, y, z | turn it, take it away, another like it, undo |
| w a s d, q e, r v, = - | move, turn, tilt, in and out |
| 1 2 3 4 5 0 | the yard, the shipyard, Williamsburg, Washington, Virginia, the earth |
| , . n | sun back and on a quarter hour, sun as it is now |
| m m | measure between two places |
| f | stand on the ground and walk |
| click, tab | select |
| \` (under escape) | the console |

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
    add letter note text="KEEP OFF|THE GRASS"
    add cardstock yaw=view color=red
    put note yard_picnic_table

Any `key=value` can be hung on anything; `info` shows them. A few keys mean something: `lat lon alt msl on yaw pitch roll size scale color label text show clear level hide`. `help` lists the commands and `defs` the kinds of thing.

A new kind of thing is a few shapes, and copies of it all change when it does:

    def slab "paving slab, 2 x 2 ft x 2 in"
      box 0 0 0  2ft 2ft 2in concrete
    }

[world/standard.cfg](world/standard.cfg) has the standard objects and explains the shapes. `goto ford` for the carrier, `defs folded` for her aircraft. [world/virginia.cfg](world/virginia.cfg) is the first world, with the one-off things. [world/jamestown.cfg](world/jamestown.cfg) has the three ships of 1607: `goto susan_constant`. [world/james_fort.cfg](world/james_fort.cfg) has the fort behind them: `goto james_fort`.

## What you place stays

Whatever you add, move, change or delete is still so the next time, without saving. It is written a moment after each change, beside the world it was done to: `world/virginia.cfg` is never touched, and what you did to it is in `world/virginia.placed.cfg`, as commands. A newer `virginia.cfg` keeps your things.

Things you put down with the cursor rest on what is under it: a table, a roof, another sheet. `on=` says which. Take the table away and the paper is on the ground.

`revert` goes back to the world as it came. Neither that nor `clear` throws away what was placed: it is moved to a file with the date in its name, and `load` brings it back. `save world/mine.cfg` writes everything to one file, to give to someone or to start from. With two windows on one world, only the first one keeps things. `--shot` and `--batch` only keep what they are told to, with `keep`.

## How exact

* Lengths are GMP rationals: 1/8 in is 127/40000 m and stays so. Places are 256 bit degrees on the WGS 84 spheroid, worked out to earth-centred metres in 256 bits. Only the distance from your eye to a thing is ever rounded to a double.
* Sea level is the spheroid itself. The real sea is up to a hundred metres off it (about 35 m around here); that is left out.
* The sun is where it would be to a few hundredths of a degree, and half a degree wide, so shadows have soft edges.

## How rough

* Heights are samples about 280 m apart over Virginia, 70 m along the way from the shipyard to DC, 30 m in James City County and round the shipyard, 10 m in the yard itself. The rest of the world is crude, about 9 km.
* On the far side, samples are about 1 km apart from the Hindu Kush to Sichuan, 250 m along the Himalaya, Karakoram, Pamir and Tian Shan and in New Zealand's Southern Alps, Papua, Borneo, Japan and Kamchatka, and 65 m round 25 famous summits: `goto everest 25km 0 70`, `goto k2 14km 20 72`, `goto aoraki`.
* Those heights are radar, which runs low on sharp summits: usually 40 to 250 m under the published height (Everest is 8729 m here, not 8849). Namcha Barwa is the worst, with the ground at its summit about 1500 m too low. `info everest` has the published height.
* Finer than that, the ground's texture is made up. It is there so that there is something to see, not because it is so.
* I-64, I-95, I-395 and I-664 have the lanes the map says, 12 ft each, and standard shoulders. Other roads are one width for their kind. All of them lie on the ground: no bridges or overpasses yet.
* Plain buildings are outlines from the map pulled up to a height, which is often a guess.
* Landmarks are the published size overall and eyeballed in between. Definitions that say "about" are looser.

To sharpen a place, bake another box of it: see `tools/bake.py` (`layer`, or `mountain` where the ground is steep). Whose data it is: [data/CREDITS.txt](data/CREDITS.txt).

## Where things are

    src/pw.h      every struct
    src/units.c   exact lengths          src/geo.c     the spheroid and the sun
    src/data.c    ground, roads, blocks  src/ent.c     definitions and entities
    src/touch.c   what lies on what      src/keep.c    what you place stays
    src/render.c  the picture            src/cmd.c     commands, keys, undo, save
    src/con.c     console and labels     src/main.c    the window: xcb and shared memory

## Not yet

Sound (pipewire), reading the keyboard and mouse straight from hidraw, and a wasm build for the browser. Only `main.c` knows about xcb, so another screen means another `main.c`.
