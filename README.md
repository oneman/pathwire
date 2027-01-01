# pathwire

A scientific earth dollhouse: a whole earth, ray traced, with things of exact size standing on it.

![Washington](doc/washington.jpg)

It is one world the size of the real one. You can look at all of it, or at the 32nds on a one foot steel ruler lying in a field near Jamestown, and zoom between the two without a seam.

| | |
|---|---|
| ![The World War II Memorial, looking to Lincoln's](doc/ww2_memorial.jpg) | ![The Jefferson Memorial across the Tidal Basin](doc/jefferson.jpg) |
| ![The Capitol, from the west lawn](doc/capitol.jpg) | ![Lincoln](doc/lincoln.jpg) |
| ![The 1903 Wright Flyer on its rail at Kill Devil Hills](doc/wright_flyer.jpg) | ![The monument, and the field of the first flights](doc/kill_devil_hill.jpg) |
| ![The Army's research pier at Duck](doc/duck.jpg) | ![From its deck, out to sea](doc/duck_deck.jpg) |
| ![Surf at Duck](doc/surf.jpg) | ![The same beach from 80 m up](doc/surf_above.jpg) |
| ![The shipyard to DC](doc/route.jpg) | ![The shipyard](doc/shipyard.jpg) |
| ![Enterprise in Dry Dock 12, under Big Blue](doc/drydock.jpg) | ![Dry docks 10 and 11](doc/docks.jpg) |
| ![A Ford class carrier](doc/carrier.jpg) | ![On her flight deck](doc/deck.jpg) |
| ![Duke of Gloucester Street, Williamsburg](doc/williamsburg.jpg) | ![The Governor's Palace](doc/palace.jpg) |
| ![The Courthouse of 1770](doc/courthouse.jpg) | ![The old town, house by house](doc/old_town.jpg) |
| ![The church tower at Jamestown, about 1680](doc/jamestown_tower.jpg) | ![Inside the Memorial Church behind it](doc/jamestown_church.jpg) |
| ![The 1607 ships at Jamestown](doc/jamestown.jpg) | ![Aboard the Susan Constant](doc/susan_constant.jpg) |
| ![James Fort](doc/james_fort.jpg) | ![Inside James Fort](doc/fort_yard.jpg) |
| ![Paspahegh Town beside the fort](doc/paspahegh.jpg) | ![A house with its mats rolled up](doc/paspahegh_house.jpg) |
| ![John Smith on Jamestown Island, and who leads there](doc/john_smith.jpg) | ![The way there, from the far side of the earth](doc/guide.jpg) |
| ![Standard objects](doc/yard.jpg) | ![A steel ruler](doc/ruler.jpg) |
| ![Everest, from the south](doc/everest.jpg) | ![K2](doc/k2.jpg) |

## Run it

    apt install gcc make pkg-config libgmp-dev zlib1g-dev libxcb1-dev libxcb-shm0-dev libvulkan-dev glslang-tools libpipewire-0.3-dev
    make
    ./pathwire

`make check` tests the numbers and the commands, and drives the interstate from the shipyard to DC and back to see that it is all there and that you fit under every bridge. The Makefile has the package names for Arch and Fedora.

The graphics card draws it, by tracing rays, if it can (Vulkan 1.2 with ray queries: an RTX card, an RX 6000 or an Arc, or newer). If it cannot, or Vulkan was not there to build with, the processor draws a plainer picture. `--soft` asks for that one.

    ./pathwire WORLD.cfg                         start in another world
    ./pathwire --shot a.png 1920x1080 --exec "goto shipyard 2km 20 65"      a picture, no window needed
    ./pathwire --batch --exec "dist shipyard us_capitol"                    just answers

### With no desktop

`pathwire_drm` is the same pathwire without a window: no X, no Wayland, no compositor. It has the whole screen of a text console, puts its picture there through the kernel (DRM), and reads the keyboard, the mouse and a gamepad from the kernel too (hidraw). The graphics card still draws by Vulkan, and sound still goes through PipeWire.

    make pathwire_drm
    tools/permissions.sh            once: lets you read the keyboard and the mouse. It asks for your password
    ./pathwire_drm --check          what is there and what is missing. Takes nothing, so run it anywhere

Then press Ctrl Alt F3, log in, and

    ./pathwire_drm

**Ctrl Q** leaves. Ctrl Alt F1 to F12 goes to another console, or back to the desktop, and it is still there when you return. All else is as below. `--size 2560x1440@144` picks another of the screen's own sizes, `--screen DP-2` another screen.

If the picture is scrambled, `--copy` has each one copied to the screen instead of read straight from the graphics card. If it dies, the console comes back by itself.

`tools/permissions.sh` lets in only the keyboards, mice and gamepads that are plugged in when you run it, and only for whoever is logged in at the computer itself. Run it again for a new keyboard. Mind that any program you run can then read what is typed on that keyboard, in any window. `--show` prints the rules and changes nothing, `--undo` takes them out. A laptop's own keyboard is usually not a hid device, and then this cannot use it.

## Get about

Everything glides. It starts and stops softly, a drag coasts on after you let go, and the speed fits your height: a crawl beside a ruler, a continent a second from space. Going to a place is a flight there. You can go right round the earth in any direction, over the poles too.

| | |
|---|---|
| wheel | nearer and farther, to and from what is under the cursor |
| left drag, right drag | slide the earth, turn round |
| w a s d or the arrows | glide; hold shift to go faster |
| q e, r v | turn, tilt |
| space c, = - | up, down, in and out |
| **f** | fly: be somewhere and look out. w goes where you look, drag to look. f again to stop |
| **j** | have the one who leads take you there; j again, or moving, stops it |
| 1 2 3 4 5 0 | fly to the yard, the shipyard, Williamsburg, Washington, Virginia, the whole earth |
| o, k | a sheet of letter paper, or of cardstock, where the cursor is |
| shift + left drag | slide what is selected |
| [ ], x, y, z | turn it, take it away, another like it, undo |
| , . n | sun back and on a quarter hour, sun as it is now |
| u | sound off and on |
| **h** | what is written over the picture off and on: the time, where you are, how long pathwire has been running, and the rest |
| m m | measure between two places |
| click, tab | select |
| t | the chatbox: say something, to pathwire or to Claude |
| \` (under escape) | the console |

A drag to the right looks right and a drag up looks up. `set invert 1` turns up and down about, and `set mouse .5` turns you half as far. The screen's own cursor is hidden over the picture; a small cross shows where the mouse points while it moves, and `set pointer 0` does without.

`walk` puts you on foot, eyes 1.7 m up. `set speed 2` goes faster, `set glide 2` is softer and `set glide 0` is not at all.

While you move, sharpness gives way to speed if the machine needs it, and comes back when you stop. `set fast 0` never lets it.

### Straight from the devices

A gamepad works, and a drag that turns you is not stopped by the edge of the screen, once pathwire may read them from `/dev/hidraw*`. That is root's alone at first. `tools/permissions.sh` lets you in (see above), or `devices` in the console lists what is plugged in and prints the udev lines that let you read exactly those.

| gamepad | |
|---|---|
| sticks | left glides, right turns and tilts |
| triggers | right nearer, left farther |
| buttons 5 and 6 (shoulders) | down, up |
| buttons 1 to 4 | fly, go to what is selected, sun as it is now, select the next |
| cross | up and down: in and out. Left and right: the sun |

`bind pad1 ...` changes a button, as `bind` does for keys. An Xbox pad on a cable does not speak hid and is not seen; over Bluetooth it is.

The keyboard can be read this way too, but then so can any program you run read what you type on it, so its line comes with a warning and you lose little without it. pathwire takes only the keys that move you from there, only while its window has the keyboard; everything typed comes from the window. `set hidraw 0` turns all of it off.

## Being led somewhere

A glowing red box the size of a man, `the rediculos assitor subagent`, leads to the John Smith statue on Jamestown Island from wherever you are. It keeps a few steps ahead of you on the way, or at that edge of the picture if you look elsewhere, with how far it still is written over it. Fly after it, or press **j** and it takes you: from the far side of the earth that is 50 seconds. Drag to look about on the way. Once you are there it stands beside the statue, and is a thing like any other. On a board in front of the statue is the message that asked for all this.

`guide us_capitol` has it lead somewhere else, `guide off` sends it away, `follow` is what **j** does. Anything can lead: `set NAME leads=PLACE`, where PLACE is a name or LAT,LON. `front=8m` on a thing says how far in front of it you are taken. With `--bare` nothing leads until you say `guide` or `follow`.

## The picture

Every pixel is a ray sent out to see what it meets, a second one to the sun, and a third off whatever it met to find the light that comes from everywhere else. Shadows, the shade under a bus, a reflection in its windows and the colour of the sky are all that same light. Nothing is painted in to look like them.

* The air is the real one: how much of it there is at each height, and what it does to each colour. The blue, the haze and the sunset come out of that.
* From Cape Henry down past Oregon Inlet the sea breaks on the beach. Swell slows as the bed comes up, stands higher, and falls over where it is too high for the depth; what is left of it runs up the sand and drains back. `set swell 2` is a rough day, `set sea 0` holds it still. While waves are in sight the graphics card keeps working, even if you do not move.
* Trees near you stand one by one. Within 110 m each has all its leaves, some 20,000, or its needles, and the sun comes through between them; from there on it has a few hundred clumps. Further off still a wood is a surface with the height of its trees.
* Go indoors by day and it is dark at first. Then your eyes get used to it.
* One ray a pixel is grainy, so each frame builds on the ones before it. Stop, and it goes on adding rays until the picture is still.

`set shadow 0`, `set trees 0` and `set air 0` take those away, and `set fullbright 1` all the light.

## What you hear

What there would be to hear where you are, worked out from what is there and played through PipeWire: wind in your ears, leaves, water at a shore, traffic on the big roads with single cars going by when you stand near, and crickets when the night is warm enough for them. It gets fainter with distance as it should, comes from the side it is on, and thins out with the air, so from space there is nothing.

By the open sea you hear the waves you see: each one roars as it goes over, thumps as it falls on the sand, and hisses as its foam gives out, louder from the side it is on.

There are no recordings; `src/sound.c` makes all of it. How loud each thing is, is a sensible guess and not a measurement.

`u` turns it off and on, `set sound .3` is quieter, and `set wind 12` is a windy day. `listen` says how many decibels of what there are, and `listen FILE.wav 20` records it. Anything can make a sound: `set shipyard sound hum` and `set shipyard loud 90`, in decibels a metre away.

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

Any `key=value` can be hung on anything; `info` shows them. A few keys mean something: `lat lon alt msl on up yaw pitch roll size scale color label text show clear trees level hide leads front`. Trees keep out of the circle round a thing; `clear=60m` keeps them and plain buildings that far off, and with `trees=close` they stand anywhere but on it. `help` lists the commands and `defs` the kinds of thing.

A new kind of thing is a few shapes, and copies of it all change when it does:

    def slab "paving slab, 2 x 2 ft x 2 in"
      box 0 0 0  2ft 2ft 2in concrete
    }

One thing can be made of others: `use slab 0 2ft 0` inside another `def` stands a paving slab there. A whole house is one line, and so is the fence round it:

    def cottage "a house with its fence" level
      house 0 0 0  9m 6m 3m 6.4m  boards color=#dcd3bb bays=3 dormers=2 chimneys=l
      fence pickets 1.1m  -8m -7m 0  -.6m -7m 0
      fence gate 1.1m  -.6m -7m 0  .6m -7m 0
      fence pickets 1.1m  .6m -7m 0  8m -7m 0
    }

[world/standard.cfg](world/standard.cfg) has the standard objects and explains the shapes. `goto ford` for the carrier, `defs folded` for her aircraft. [world/virginia.cfg](world/virginia.cfg) is the first world, with the one-off things. [world/mall.cfg](world/mall.cfg) has the National Mall in Washington: `goto us_capitol`, `goto lincoln_memorial`, `goto jefferson_memorial`, `goto ww2_memorial`, `goto vietnam_wall`, `goto washington_monument`. [world/williamsburg.cfg](world/williamsburg.cfg) has the old town of Williamsburg: `goto palace`, `goto williamsburg_capitol`, `goto bruton_church`, `goto wren_building`, `goto raleigh_tavern`, and every house by its name. [world/jamestown_island.cfg](world/jamestown_island.cfg) has Jamestown Island as it is today: `goto jamestown_church`, `goto fort_palisade`, `goto pocahontas`, `goto archaearium`. [world/shipyard.cfg](world/shipyard.cfg) has the dry docks, piers and cranes of the Newport News shipyard: `goto dry_dock_12`, `goto big_blue`. [world/duck.cfg](world/duck.cfg) has the Army's research pier at Duck, North Carolina: `goto duck_pier`, `goto duck_tower`, `goto crab_1`. [world/wright.cfg](world/wright.cfg) has the Wright brothers' field at Kill Devil Hills, 11 miles down the beach from it: `goto wright_flyer`, `goto flight_4`, `goto wright_monument`. `add wright_flyer` puts a Flyer wherever you are. [world/jamestown.cfg](world/jamestown.cfg) has the three ships of 1607: `goto susan_constant`. [world/james_fort.cfg](world/james_fort.cfg) has the fort behind them: `goto james_fort`. [world/paspahegh.cfg](world/paspahegh.cfg) has the Powhatan town in the woods beside it: `goto paspahegh`. [world/john_smith.cfg](world/john_smith.cfg) has the statue on Jamestown Island: `goto john_smith_statue`, `goto ryans_message`.

## The chatbox

`t` opens a brown box over the bottom of the picture: four lines of 79 big letters. Enter sends what you typed and leaves the box open for more. Escape sends it too and closes the box. Control and u wipes it, and up and down bring back what you said before.

If it is a command it is done, the same as in the console, and what comes of it shows above the box. If it is not, it is for Claude: "make the pier longer", or "what is that tower?". A sentence that only begins like a command, such as "clear the trees", is not one.

![The chatbox, and what was said before](doc/chatbox.jpg)

Everything you say is also written on a sheet of white letter cardstock, in the same letters and with the date and time, which hangs in the air where you said it, facing you. Click it and press x to take it away. `undo` undoes what a command did, but not that you said it.

* `say TEXT` in the console is the same without the box. All of the rest of the line is the text.
* It goes into the run as a line that begins with `said` (see below), and so to GitHub with your next savepoint. Claude looks there for what the origin player said, with `tools/messages.sh`, does it, and sends a pull request. Only the origin player's words get there, and Claude acts on nobody else's.
* `tools/messages.sh` prints what was said to Claude in every run on `main`, with when, where, and which way you were looking.

## What you place stays

Whatever you add, move, change or delete is still so the next time, without saving. It is written a moment after each change, beside the world it was done to: `world/virginia.cfg` is never touched, and what you did to it is in `world/virginia.placed.cfg`, as commands. A newer `virginia.cfg` keeps your things.

Things you put down with the cursor rest on what is under it: a table, a roof, another sheet. `on=` says which, and `up=` how far up it if that is not its top, such as a deck under a mast. Take the table away and the paper is on the ground.

`revert` goes back to the world as it came. Neither that nor `clear` throws away what was placed: it is moved to a file with the date in its name, and `load` brings it back. `save world/mine.cfg` writes everything to one file, to give to someone or to start from. With two windows on one world, only the first one keeps things. `--shot` and `--batch` only keep what they are told to, with `keep`.

## Playing is building

A world is its file and everything its origin player has done in it. Each time they play, the run is recorded like a Quake demo: where they were, and what they added, moved, changed or took away. The next time, for everybody, the world is as they left it and you start where they stopped.

    runs                     how the world got to be as it is, run by run
    play                     the last run again, as it happened; play 3, play 3 x4
    rewind 3                 the world as it was after run 3; rewind 0 is before any. undo comes back

While a run plays, escape or moving stops it and leaves you there, in the world as it is now. From any of those you can go your own way: what you do then is yours, as above, and stays on your computer.

### Being the origin player

    origin on

in the console, once. It holds for that one clone and no other. From then on, there, every run is recorded and a red dot says so. When you close the window it is committed and pushed to `main`, and is part of the world. `savepoint NAME`, or control and s, does that without stopping. **Anyone who can see the repository can see where you went, when, and everything you wrote on things or said in the chatbox.**

* A run is `world/virginia.runs/DATE-TIME.run`: a time and a command on each line. Once finished it never changes, so two of them cannot collide. Moving all the time is some 20 kB a minute, a quarter of that in git; standing still is nothing.
* `tools/share.sh` makes one commit with only the runs in it, on top of the newest `main`. Your branch, your files and your unpushed work are left alone, and it does not pull for you.
* No network, or a crash: the run is safe on your disk and goes with the next one.
* `./pathwire --norecord` is a run that is not recorded, kept or sent. `--shot`, `--batch` and `tryout` never are. `--bare` is the world's file without its runs.
* `git config pathwire.remote` and `pathwire.branch` send them elsewhere than to `main` of `origin`. In a fork, you are the origin player of the fork.

A run cannot break a world: whatever in it no longer fits, because the thing it moved is gone from the file, is left out and counted.

## How exact

* Lengths are GMP rationals: 1/8 in is 127/40000 m and stays so. Places are 256 bit degrees on the WGS 84 spheroid, worked out to earth-centred metres in 256 bits. Only the distance from your eye to a thing is ever rounded to a double.
* Sea level is the spheroid itself. The real sea is up to a hundred metres off it (about 35 m around here); that is left out.
* The sun is where it would be to a few hundredths of a degree, and half a degree wide, so shadows have soft edges.

## How rough

* Heights are samples about 280 m apart over Virginia, 70 m along the way from the shipyard to DC, 30 m in James City County and round the shipyard, 2 m in the yard itself. On the Outer Banks they are 65 m apart, 10 m in Duck and Kill Devil Hills, and 2 m round the pier and on the Wright brothers' field. They are 2 m apart in the old town of Williamsburg and on the west end of Jamestown Island. In the middle of Washington they are 10 m apart, 2 m on the National Mall, and half a metre where the ground is part of a memorial. The rest of the world is crude, about 9 km.
* On the far side, samples are about 1 km apart from the Hindu Kush to Sichuan, 250 m along the Himalaya, Karakoram, Pamir and Tian Shan and in New Zealand's Southern Alps, Papua, Borneo, Japan and Kamchatka, and 65 m round 25 famous summits: `goto everest 25km 0 70`, `goto k2 14km 20 72`, `goto aoraki`.
* Those heights are radar, which runs low on sharp summits: usually 40 to 250 m under the published height (Everest is 8729 m here, not 8849). Namcha Barwa is the worst, with the ground at its summit about 1500 m too low. `info everest` has the published height.
* The surf is worked out, not forecast: one swell every 9 seconds, square on to the beach, over a bed that is a plain beach's with one bar 150 m out. Where the edge of the water is comes from the map. Only the ray tracer draws it.
* Finer than that, the ground's texture is made up. It is there so that there is something to see, not because it is so.
* The map says which squares are wooded, not where each tree stands: those are made up, and so are the lone trees in open country. Where the ground is mapped to 2 m, at Duck's pier, the Wright brothers' field, in old Williamsburg, on Jamestown Island and on the National Mall, grass and sand have none.
* I-64, I-95, I-395 and I-664 have the lanes the map says, 12 ft each, and standard shoulders. Other roads are one width for their kind.
* The bridges within 400 m of that route are where the map has them, but the map does not say how high they are. The Wilson Bridge has its published 70 ft over the channel; for the rest it is worked out: 16 ft 6 in over what they cross, straight from end to end, and ramps no steeper than their kind of road where there is room. Railings, piers and banks are made up. Away from the route roads lie on the ground. `on=bridge` puts a thing on one.
* Plain buildings are outlines from the map pulled up to a height, which is often a guess. In the shipyard 1,441 of them have the height a laser scan measured in 2013.
* The shipyard's docks, piers, seawalls and quay cranes are where that scan has them. Newer things are from the published sizes and satellite pictures: the 315 ton crane, Enterprise at the river end of Dry Dock 12, the first pieces of the next carrier, and Dry Dock 3 filled in. Colours, and how the cranes are braced, are by eye.
* The pier at Duck, its lab, sheds, tower, masts and the two CRABs in the yard are where laser scans of 2014 and 2019 to 2020 have them, to about 10 cm along the pier and half a metre elsewhere. 944 houses near it have measured heights. The beach is as it was then, and storms and new sand move it. Colours, doors and windows, railings and bracing are by eye.
* The 1903 Wright Flyer is measured from the Smithsonian's 3D scan of it, to about a centimetre. Its wings are drawn untwisted and its rudder straight. How thick the wires are is by eye.
* The monument, markers, sheds and visitor center on the Wright brothers' field are where a laser scan of 2019 to 2020 has them. The four markers come out at 120.3, 174.9, 200.4 and 851.9 ft from the boulder, and the flights were 120, 175, 200 and 852 ft. 1,922 buildings in the town round it have measured heights. The monument's carving, the boulder's faces, doors, windows and colours are by eye. The Flyer itself is in Washington.
* The Capitol, the Lincoln, Jefferson, World War II and Vietnam memorials and the Washington Monument's flags are where a laser scan of 2014 has them, to about 10 to 20 cm: outlines, terraces, stairs, columns and domes. The words on the walls, the 36 states and their years, the 56 pillars' names and the 4,048 gold stars are the real ones. Colours, windows and doors, carving and faces are by eye, and so is which side of the World War II Memorial its first pillar is on. The Capitol is empty inside, and the names on the Vietnam wall are left out.
* 10,043 buildings round the Mall have the height that scan measured. The museums are still the map's plain outlines, two of them with their domes, and the Korean War, Martin Luther King and Grant memorials are not here yet.
* The old town of Williamsburg is 574 houses, stables, kitchens and privies where the map has them, each with its name. A laser scan of 2013 gave every one its walls' height, its roof's shape and pitch, its chimneys and its dormers: a typical roof is within 20 cm of the scan, and where trees hid a small one its height is a guess. The Governor's Palace, the Capitol, the Courthouse, the Magazine, Bruton Parish Church and the Wren Building are made by hand from the same scan and from descriptions of them. The fences, gates and garden walls, 23 km of them, are the map's. Windows, doors, steps and most colours are by eye, all are empty inside, and the gardens' beds and hedges are not here yet.
* 877 other buildings round that town have the height that scan measured.
* The west end of Jamestown Island was measured in a laser survey of 2010, at two points to a square metre: the ground, the trees, the church and its tower, the museums, and the seawall of 1901, which has the same slope all along. The palisade, walls, fences and footbridge stand where the map has them. Windows, doors, colours, the inside of the church and which way Pocahontas faces are by eye. The stone at the foot of the seawall is newer than the survey, and each piece of it is made up. Light does not go through glass here, so the church's windows have their lead but no panes, or it would be black inside. The fort of 1607 itself is built again a mile up the river, in [world/james_fort.cfg](world/james_fort.cfg).
* John Smith is where a laser scan of 2010 has him, to about half a metre, and 20 ft high with his pedestal, as published. The words on it are the real ones. That he faces square out over the river, how much of the 20 ft is granite, and all his shapes and colours are by eye.
* Roads in tunnels are not drawn. The Colonial Parkway goes under Williamsburg, and only its two mouths are to be seen. It and the old town's streets have no lines painted on them, as they have none.
* Landmarks are the published size overall and eyeballed in between. Definitions that say "about" are looser.
* The Ford class carrier's deck, elevators, catapults, wires and island are where an overhead photo of CVN 78 has them, to about half a metre. How high things on her sides and island stand is by eye.

To sharpen a place, bake another box of it: see `tools/bake.py` (`layer`, or `mountain` where the ground is steep). Whose data it is: [data/CREDITS.txt](data/CREDITS.txt).

## Where things are

    src/pw.h      every struct
    src/units.c   exact lengths          src/geo.c     the spheroid and the sun
    src/data.c    ground, roads, blocks  src/ent.c     definitions and entities
    src/touch.c   what lies on what      src/keep.c    what you place stays
    src/runs.c    runs: record, play     tools/share.sh  and send them to GitHub
    src/chat.c    the chatbox            tools/messages.sh  what was said in it to Claude
    src/render.c  the processor's picture  src/cmd.c     commands, keys, undo, save
    src/rt.c      ray tracing: Vulkan    src/world.comp  the same, on the card
    src/trees.c   where trees stand      src/house.c   a house or a fence from one line
    src/con.c     console and labels
    src/main.c    the window: xcb        src/hid.c     keyboard, mouse, gamepad: hidraw
    src/pathwire_drm.c  no window: DRM   tools/permissions.sh  who may read those
    src/sound.c   what you hear: pipewire  src/guide.c   what leads you somewhere

## Not yet

A wasm build for the browser. Only `main.c` knows about xcb, so another screen means another `main.c`, as `pathwire_drm.c` is.
