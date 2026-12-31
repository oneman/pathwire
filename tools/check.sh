#!/bin/sh
# the commands: what they print when given these is known. Run by: make check
cd "$(dirname "$0")/.." || exit 1
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT; bad=0
n=100
want() { # what, commands, text it must print, world. Four at a time; said waits for them and tells
  n=$((n + 1)); ( got=$(./pathwire ${4:-} --batch --size 640x360 --exec "$2" 2>&1)
  case "$got" in *"$3"*) echo "ok     $1" ;; *) echo "WRONG  $1: wanted '$3', got:"; echo "$got" | sed 's/^/         /' ;; esac ) >"$t/$n.said" &
  [ $((n % 4)) -ne 0 ] || wait
}
said() { wait; cat "$t"/*.said; if grep -q '^WRONG' "$t"/*.said; then bad=1; fi; rm -f "$t"/*.said; }
here='clear; goto 37.2341 -76.7826 10m; add ruler r1 yaw=33.25 serial=42 note="top drawer"; copy r1 r2 serial=43'
want "anything can be hung on a thing"     "$here; info r1" 'top drawer'
want "a copy keeps it, but for what differs" "$here; info r2" '43'
want "moved an eighth of an inch"          "$here; put r2 37.2341,-76.7826; put r1 37.2341,-76.7826; move r2 1/8in 0; dist r1 r2" '1/8 in'
want "moved a 64th of an inch"             "$here; put r2 37.2341,-76.7826; put r1 37.2341,-76.7826; move r2 0 1/64in; dist r1 r2" '1/64 in'
want "a row of copies"                     "$here; array r1 4 0 6in; list r1" '4'
want "undo takes the row away"             "$here; array r1 4 0 6in; undo; list r1_" '0'
want "a new kind of thing"                 'clear; goto jamestown; def slab "a slab"; box 0 0 0 2ft 1ft 1in steel; }; add slab s; info s' '2 ft'
want "a bad shape is refused"              'def z "q"; blob 0 0 0; }' 'no such shape'
want "a shape that ends as another"        'clear; goto jamestown; def hull "a hull"; loft 0 2ft  -1ft 0 1ft 0 0 6ft  -2ft 0 2ft 0 0 8ft; }; add hull h; info h' '8 ft 0 in long, 4 ft 0 in wide, 2 ft 0 in high'
want "but not with a corner missing"       'def z "q"; loft 0 1m  0 0 1 0 1 1 0 1  0 0 1 0 1 1; }' 'as many corners'
want "the carrier, nets and platforms and all" 'info ford' '1113 ft long, 286 ft wide, 250 ft high'
want "Dry Dock 12, walls and all"          'info dry_dock_12' '2245 ft long, 325 ft wide'
want "Big Blue, to the top of its trolley" 'info big_blue' '255 ft high'
want "the pier at Duck, piles and all"      'info duck_pier' '1871 ft long, 22 ft 3.7 in wide'
want "and its tower behind the dune"       'dist duck_pier duck_tower' '292'
want "the Wright Flyer, wing tip to wing tip" 'info wright_flyer' '40 ft 4 in long, 21 ft 0.4 in wide'
want "and how far the fourth flight went"  'dist first_flight_boulder flight_4' '852 ft'
want "and so is the Susan Constant"        'info susan_constant' '116 ft long'
want "the fort's church, with its doorstep" 'info james_fort_church' '67 ft 3.2 in long, 26 ft 10.6 in wide'
want "a Powhatan house, mats and all"      'info paspahegh_house_3' '22 ft 10.1 in long, 13 ft 9.2 in wide'
want "a file of commands is done"          'clear; exec world/jamestown.cfg; goto jamestown; add discovery d; info d' '66 ft long over her spars'
mkdir -p "$t/else/world"; echo 'echo not this one' >"$t/else/world/virginia.cfg"
if (cd "$t/else" && env -u PATHWIRE "$OLDPWD/pathwire" --batch --exec "info us_capitol") 2>&1 | grep -q "not this one\|there is no"; then echo "WRONG  started from elsewhere it reads what lies there"; bad=1; else echo "ok     its own world, wherever it is started from"; fi
want "a place off the earth is refused"    'clear; add ruler x lat=99; info x' 'there is no x'
want "peaks know their published height"   'info everest' '8849 m'
want "yard to capitol"                     'dist shipyard us_capitol' '217 km'

# what is placed stays: two starts of the same world, the second told nothing
table='add picnic_table table lat=37.2341 lon=-76.7826 yaw=20'
for w in 1 2 3 4 5; do printf 'clear\n%s\nadd ruler r lat=37.2342 lon=-76.7826\n' "$table" >"$t/w$w.cfg"; done
want "letter paper is 11 in long"          "$here; add letter p; info p" '11 in long, 8-1/2 in wide'
want "cardstock is 9 thousandths thick"    "$here; add cardstock p; info p" '0.009 in high'
want "paper lies on the table, 30 in up"   "$here; $table; add letter p; put p table; dist p table" 'straight through 762 mm  2 ft 6 in'
want "and on a bridge, 106 ft over the James" 'clear; add letter p lat=37.5319 lon=-77.42992 on=bridge; add letter q lat=37.5319 lon=-77.42992; dist p q' 'straight through 32.4'
want "and on the ground if the table goes" "$here; $table; add letter p; put p table; move table 5m 0; dist p table" 'straight through 5.00 m'
want "or on a deck with a mast above"      "$here; def m \"m\"; box 0 0 0 4m 4m 1m; cyl 0 0 1m 0.1m 9m; box 0 0 8m 4m 0.2m 0.2m; } ; add m m lat=37.2341 lon=-76.7826; add letter p on=m up=1m; set p lon=-76.782610; dist p m" 'straight through 1.3'
want "paper lies on a hull or a wing"      "$here; def hull \"h\"; loft 0 2 -1 -2 1 -2 1 2 -1 2  -2 -3 2 -3 2 3 -2 3; } ; add hull h lat=37.2341 lon=-76.7826 msl=30m; add letter p; put p h; dist p h" 'straight through 2.00 m'
said
want "a sheet is placed and written on"    'add letter p text="stay|put" lat=37.23410123456789012345 lon=-76.7826 on=table; del r; keep' 'kept: 1 thing' "$t/w1.cfg"
want "whatever is written on it"           'add letter p lat=1 lon=1 text="a; b \"c; d\" // e"; add letter q lat=1 lon=1 text="x;y"; keep' 'kept: 2 things' "$t/w5.cfg"
want "one is placed, all is cleared"       'add letter p lat=1 lon=1; keep; clear; add letter q lat=2 lon=2; keep' 'is still in' "$t/w2.cfg"
want "one is placed and taken back"        'add letter p lat=1 lon=1; keep; undo; keep' 'kept: 0 things' "$t/w3.cfg"
want "one is placed"                       'add letter p lat=1 lon=1; keep' 'kept: 1 thing' "$t/w4.cfg"
said; echo 'add letter p lat=5 lon=5' >>"$t/w4.cfg"
want "it is there next time, to the digit" 'info p' 'lat = 37.23410123456789012345' "$t/w1.cfg"
want "and still on the table"              'info p' 'on = table' "$t/w1.cfg"
want "with every word on it"               'info p' 'text = a; b "c; d" // e' "$t/w5.cfg"
want "and on the other"                    'info q' 'text = x;y' "$t/w5.cfg"
want "what was taken away stays away"      'info r' 'there is no r' "$t/w1.cfg"
want "a cleared world stays clear"         'list' '1 thing placed' "$t/w2.cfg"
want "an undone sheet stays undone"        'info p' 'there is no p' "$t/w3.cfg"
want "a new p in the world leaves ours be" 'info letter_1' 'lat = 1' "$t/w4.cfg"
said
want "revert brings back the world"        'revert; list' 'picnic_table' "$t/w2.cfg"
said
./pathwire --batch --exec "$here; move r2 0 1/64in; def w \"a thing\"; box 0 0 0 1in 2in 3in steel; }; add w w1; save $t/a.cfg" >/dev/null
./pathwire "$t/a.cfg" --batch --exec "save $t/b.cfg" >/dev/null
if [ -s "$t/a.cfg" ] && tail -n +2 "$t/a.cfg" >"$t/a" && tail -n +2 "$t/b.cfg" >"$t/b" && cmp "$t/a" "$t/b"; then echo "ok     saved, loaded and saved again is the same"; else echo "WRONG  save and load"; diff "$t/a.cfg" "$t/b.cfg" | head; bad=1; fi
./pathwire --batch --exec "save $t/v.cfg" >/dev/null; ./pathwire "$t/v.cfg" --batch --exec "save $t/w.cfg" >/dev/null
if tail -n +2 "$t/v.cfg" >"$t/v" && tail -n +2 "$t/w.cfg" >"$t/w" && cmp "$t/v" "$t/w"; then echo "ok     and so is the whole first world"; else echo "WRONG  save and load of virginia"; diff "$t/v" "$t/w" | head; bad=1; fi
want "the interstate is loud from its verge" "goto 37.3013 -76.68507 5m; listen $t/s1.wav 1; listen" "road       7"
want "crickets on a night in July"         "sun 2026-07-15 23:30; goto 37.26 -76.75 3m; listen $t/s2.wav 1; listen" "crickets"
said
if [ "$(head -c 12 "$t/s1.wav" | tail -c 4) $(wc -c <"$t/s1.wav")" = "WAVE 192044" ]; then echo "ok     and there is a recording of it"; else echo "WRONG  the recording"; bad=1; fi
if ./pathwire --batch --exec "goto 37.3 -76.7 8000km; listen $t/s3.wav 1; listen" | grep -q " dB"; then echo "WRONG  a sound in space"; bad=1; else echo "ok     space is silent"; fi
want "a flight all over with no holes in the ground" "tryout" " 0 with holes"
exit $bad
