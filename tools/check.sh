#!/bin/sh
# the commands: what they print when given these is known. Run by: make check
cd "$(dirname "$0")/.." || exit 1
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT; bad=0
want() { # what, commands, text it must print
  got=$(./pathwire --batch --exec "$2" 2>&1)
  case "$got" in *"$3"*) echo "ok     $1" ;; *) echo "WRONG  $1: wanted '$3', got:"; echo "$got" | sed 's/^/         /'; bad=1 ;; esac
}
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
want "the carrier is her published size"   'info ford' '1106 ft long, 256 ft wide, 250 ft high'
want "and so is the Susan Constant"        'info susan_constant' '116 ft long'
want "the fort's church, with its doorstep" 'info james_fort_church' '67 ft 3.2 in long, 26 ft 10.6 in wide'
want "a file of commands is done"          'clear; exec world/jamestown.cfg; goto jamestown; add discovery d; info d' '66 ft long over her spars'
want "a place off the earth is refused"    'clear; add ruler x lat=99; info x' 'there is no x'
want "yard to capitol"                     'dist shipyard us_capitol' '217 km'
./pathwire --batch --exec "$here; move r2 0 1/64in; def w \"a thing\"; box 0 0 0 1in 2in 3in steel; }; add w w1; save $t/a.cfg" >/dev/null
./pathwire "$t/a.cfg" --batch --exec "save $t/b.cfg" >/dev/null
if [ -s "$t/a.cfg" ] && tail -n +2 "$t/a.cfg" >"$t/a" && tail -n +2 "$t/b.cfg" >"$t/b" && cmp "$t/a" "$t/b"; then echo "ok     saved, loaded and saved again is the same"; else echo "WRONG  save and load"; diff "$t/a.cfg" "$t/b.cfg" | head; bad=1; fi
./pathwire --batch --exec "save $t/v.cfg" >/dev/null; ./pathwire "$t/v.cfg" --batch --exec "save $t/w.cfg" >/dev/null
if tail -n +2 "$t/v.cfg" >"$t/v" && tail -n +2 "$t/w.cfg" >"$t/w" && cmp "$t/v" "$t/w"; then echo "ok     and so is the whole first world"; else echo "WRONG  save and load of virginia"; diff "$t/v" "$t/w" | head; bad=1; fi
exit $bad
