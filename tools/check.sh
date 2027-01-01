#!/bin/sh
# the commands: what they print when given these is known. Run by: make check
cd "$(dirname "$0")/.." || exit 1
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT; bad=0
n=100
want() { # what, commands, text it must print, world. Four at a time; said waits for them and tells. The first world without its runs, which are for its player to change
  n=$((n + 1)); ( got=$(./pathwire ${4:---bare} --batch --size 640x360 --exec "$2" 2>&1)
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
want "a thing made of others"            'clear; goto jamestown; def leg "a leg"; box 0 0 0 1ft 2in 3ft steel; }; def bench "a bench"; use leg 0 -2ft 0; use leg 0 2ft 0 yaw=90; box 0 0 3ft 1ft 5ft 1in wood; }; add bench b; info b' '5 ft 0 in long, 1 ft 0 in wide, 3 ft 1 in high'
want "but only of what is there before it" 'def z "q"; use zz_none 0 0 0; }' 'nothing is called zz_none'
want "the carrier, nets and platforms and all" 'info ford' '1113 ft long, 286 ft wide, 250 ft high'
want "Dry Dock 12, walls and all"          'info dry_dock_12' '2245 ft long, 325 ft wide'
want "Big Blue, to the top of its trolley" 'info big_blue' '255 ft high'
want "the pier at Duck, piles and all"      'info duck_pier' '1871 ft long, 22 ft 3.7 in wide'
want "and its tower behind the dune"       'dist duck_pier duck_tower' '292'
want "the Wright Flyer, wing tip to wing tip" 'info wright_flyer' '40 ft 4 in long, 21 ft 0.4 in wide'
want "John Smith, 20 ft with what he stands on" 'info john_smith_statue' '21 ft'
want "Ryan's message, to its last word"    'info ryans_message' 'what time it is, where i am at, runtime,'
who='"the rediculos assitor subagent"'
want "who leads there, the size of a man"  "info $who" '2 ft 0 in long, 1 ft 4 in wide, 5 ft 9 in high'
want "leads there from the far side of the earth" "goto 37.0034 70.1626 8293m 225 63; follow; wait 60; info $who" 'arrived = 2'
want "or you go there yourself"           "guide; eye 37.20827 -76.77885 1.7 fly 33 100; wait 1; info $who" 'arrived = 2'
want "and anywhere else you say"           "guide us_capitol; guide" 'leads to us_capitol'
want "Lincoln, foundation and all"         'info lincoln_memorial' '259 ft long, 212 ft wide'
want "56 pillars, two pavilions, two flags" 'info ww2_memorial' '399 ft long, 386 ft wide'
want "Williamsburg, from its college to its Capitol" 'dist wren_building williamsburg_capitol' '4607 ft'
want "George Wythe's house and its chimneys" 'info george_wythe_house' '56 ft 5.2 in long'
want "the church tower at Jamestown, its foot in the ground" 'info jamestown_church' '77 ft 2 in long, 34 ft 5.4 in wide'
want "and the obelisk behind it"           'dist jamestown_church tercentenary' '254 ft'
want "a palisade of logs"                  'def f "f"; fence logs 2m 0 0 0 9m 0 0; }; add f a lat=1 lon=1; info a' '29 ft'
want "a whole house from one line"         'def h "h" level; house 0 0 0 9m 6m 3m 6m brick bays=3 dormers=2,1 chimneys=l; }; add h a lat=1 lon=1; info a' '27 ft 11 in high'
want "but not one with its roof in the ground" 'def h "h"; house 0 0 0 9m 6m 3m 2m; }' 'a house this size cannot stand'
want "and a fence with a gate in it"       'def f "f"; fence pickets 1m 0 0 0 9m 0 0; fence gate 1m 9m 0 0 10m 0 0; }; add f a lat=1 lon=1; info a' '33 ft'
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
./pathwire --bare --batch --exec "$here; move r2 0 1/64in; def w \"a thing\"; box 0 0 0 1in 2in 3in steel; }; add w w1; save $t/a.cfg" >/dev/null
./pathwire "$t/a.cfg" --batch --exec "save $t/b.cfg" >/dev/null
if [ -s "$t/a.cfg" ] && tail -n +2 "$t/a.cfg" >"$t/a" && tail -n +2 "$t/b.cfg" >"$t/b" && cmp "$t/a" "$t/b"; then echo "ok     saved, loaded and saved again is the same"; else echo "WRONG  save and load"; diff "$t/a.cfg" "$t/b.cfg" | head; bad=1; fi
./pathwire --bare --batch --exec "save $t/v.cfg" >/dev/null; ./pathwire "$t/v.cfg" --batch --exec "save $t/w.cfg" >/dev/null
if tail -n +2 "$t/v.cfg" >"$t/v" && tail -n +2 "$t/w.cfg" >"$t/w" && cmp "$t/v" "$t/w"; then echo "ok     and so is the whole first world"; else echo "WRONG  save and load of virginia"; diff "$t/v" "$t/w" | head; bad=1; fi
want "the interstate is loud from its verge" "goto 37.3013 -76.68507 5m; listen $t/s1.wav 1; listen" "road       7"
want "surf is loud at the pier at Duck"     "eye 36.1838 -75.7517 1.7 fly 70 85; listen $t/s4.wav 2; listen" "surf       6"
want "crickets on a night in July"         "sun 2026-07-15 23:30; goto 37.26 -76.75 3m; listen $t/s2.wav 1; listen" "crickets"
said
if [ "$(head -c 12 "$t/s1.wav" | tail -c 4) $(wc -c <"$t/s1.wav")" = "WAVE 192044" ]; then echo "ok     and there is a recording of it"; else echo "WRONG  the recording"; bad=1; fi
if ./pathwire --bare --batch --exec "goto 37.3 -76.7 8000km; listen $t/s3.wav 1; listen" | grep -q " dB"; then echo "WRONG  a sound in space"; bad=1; else echo "ok     space is silent"; fi

# the chatbox. say takes the rest of its line, so what follows is on a new one
nl='
'; r="$here; goto 37.2341 -76.7826 2m$nl"
want "what is said is on white cardstock"  "${r}say make it longer; \"please\"${nl}info said_1" 'text = make it longer;|"please"|| 20'
want "a command that is said is done"      "${r}say copy r1 r9 serial=9; turn r9 5${nl}info r9" 'serial = 9'
want "undo does not unsay it"              "${r}say del r1${nl}undo${nl}list said" 'said_1'
want "but undoes what it did"              "${r}say del r1${nl}undo${nl}info r1" 'top drawer'
said
told() { ./pathwire --bare --batch --exec "goto 37.2341 -76.7826 10m; add ruler r1; add ruler r2$nl$1" 2>&1 | grep -c "that is no command"; }
got=$(told "$(sed 's/^/say /' <<'END'
clear the trees
move it over there
put a lighthouse at the end of the pier
add a tree
set the sun to noon
go to jamestown
goto the john smith statue
look at that
help me find the statue
play some music
save this for later
time to go home
undo; and then paint r1 red
turn r1 around
make it longer
hello
END
)"); if [ "$got" = 16 ]; then echo "ok     sentences are for Claude, even those that begin with a command"; else echo "WRONG  of 16 sentences $got were for Claude"; bad=1; fi
got=$(told "$(sed 's/^/say /' <<'END'
goto jamestown
goto 37d14mN 76d46mW 300m 20 60
goto shipyard 2km 20 65; look 30
add billboard b1 text="James City County|founded 1634"
add cardstock yaw=view color=red
def slab "a slab"; box 0 0 0 2ft 1ft 1in steel; }; add slab s1; move s1 1ft 0
set r1 serial 43
set r1 color=red note="top; drawer"
move r1 0 1/64in
link shipyard us_capitol "the drive"
sun 2026-06-21 17:30
sun +1h
sun now
sun rate 60
fov 70
set wind 12
help goto
dist r1 r2
array r2 4 0 6in
walk
undo
END
)"); if [ "$got" = 0 ]; then echo "ok     and commands are not"; else echo "WRONG  $got commands were taken for something else"; bad=1; fi

# runs: what was done in one is so the next time. Each world here has only its own
for w in 1 2 3 4; do printf 'clear\n%s\nadd ruler r lat=37.2342 lon=-76.7826\n' "$table" >"$t/r$w.cfg"; done; mkdir "$t/r4.runs"
printf '0 add letter r lat=1 lon=1\n0 set r color=red\n0 add gone g lat=1 lon=1\n1 eye 10 20 5 fly 30 60\n1 savepoint "two words"\n2 del tab' >"$t/r4.runs/20260101-000000.run"
rec() { ./pathwire "$1" --batch --record --exec "wait .2; $2; wait .2" >/dev/null; }
rec "$t/r1.cfg" 'add letter p text="a; b" on=table lat=37.2341 lon=-76.7826; def slab "s"; box 0 0 0 1ft 1ft 1in steel; }; add slab s lat=1 lon=1; del r; wait .2; set s note=x; goto 1 2 3km 40 50' &
rec "$t/r2.cfg" 'add letter p lat=1 lon=1; wait .2; clear; add letter q lat=2 lon=2; wait .2; undo; undo; del r' &
rec "$t/r3.cfg" "add letter p lat=1 lon=1; wait .2; save $t/r3.cfg; add letter q lat=2 lon=2" &
wait; rec "$t/r1.cfg" 'add letter later lat=1 lon=1; set p text=; goto 5 6 7km 80 10'
rec "$t/r1.cfg" "echo${nl}say make it longer, and \"paint\" it${nl}say goto 5 6 7km 80 10$nl"
if [ "$(sed -n 's/^[0-9.]* \(said.*\) "20.*EST" /\1 /p;s/^[0-9.]* \(said.*\) "20.*EDT" /\1 /p' "$(ls "$t"/r1.runs/*.run | tail -1)" | tr '\n' ,)" = 'said claude "make it longer, and \"paint\" it" said_1,said command "goto 5 6 7km 80 10" said_2,' ]; then echo "ok     what is said is in the run, and who it is for"; else echo "WRONG  what was said"; cat "$(ls "$t"/r1.runs/*.run | tail -1)"; bad=1; fi
want "a run is so the next time"           'info p' 'on = table' "$t/r1.cfg"
want "with the new kind of thing in it"    'info s' 'note = x' "$t/r1.cfg"
want "and what it took away"               'info r' 'there is no r' "$t/r1.cfg"
want "and runs says how much it was"       "save $t/r1e.cfg; runs" '2 changes' "$t/r1.cfg"
want "rewind goes back to an earlier one"  'rewind 1; info p' 'text = a; b' "$t/r1.cfg"
want "or before any"                       'rewind 0; list' 'ruler' "$t/r1.cfg"
want "and undo from there to now"          'rewind 0; undo; info later' 'letter' "$t/r1.cfg"
want "undo in a run is in it too"          'list' 'picnic_table' "$t/r2.cfg"
want "a world saved over has its runs in it" 'list' 'q  ' "$t/r3.cfg"
want "played, a run does it again"         'play 1; wait .3; info r' 'there is no r' "$t/r1.cfg"
want "and leaves the world as it is"       'play 1; wait .3; stop; info later' 'letter' "$t/r1.cfg"
want "two of one name: both stay"          'info r_2' 'color = red' "$t/r4.cfg"
want "and what fits no more is left out"   'list' '1 thing done in earlier runs no longer fits' "$t/r4.cfg"
said
if grep -q '^goto 5 6 7000m 80 10' "$t/r1e.cfg"; then echo "ok     where a run ended is where the next begins"; else echo "WRONG  the last savepoint"; tail -1 "$t/r1e.cfg"; bad=1; fi
if [ -d "$t/w1.runs" ] || [ "$(ls "$t"/r1.runs/*.run | wc -l) $(ls "$t"/r1.runs | wc -l)" != "3 3" ]; then echo "WRONG  runs nobody asked for, or not finished"; bad=1; else echo "ok     and nothing is recorded that was not to be"; fi

# and how they get to GitHub: a clone with work of its own in it, and a remote that has moved on
( g="git -c user.name=me -c user.email=me@x -c init.defaultBranch=main"; mkdir "$t/up" "$t/up/world" "$t/up/tools" && cp tools/share.sh tools/messages.sh "$t/up/tools" && cd "$t/up" && $g init -q && echo clear >world/a.cfg && echo 'world/*.runs/' >.gitignore && $g add -A && $g commit -qm one || exit
  $g clone -q --bare . ../hub.git && $g clone -q ../hub.git ../here && $g clone -q ../hub.git ../other && cd ../here || exit          # never go on in the wrong place
  $g config user.name me; $g config user.email me@x; mkdir world/a.runs world/own.runs
  printf '0 eye 1 2 3 fly 4 5\n61 add letter p lat=1 lon=1\n62 said claude "a \\"b\\"; c" "2026-01-01 00:00:00 EST" said_1\n' | tee world/a.runs/1.run >world/own.runs/1.run; echo mine >>world/a.cfg; $g commit -qam private; echo half >>.gitignore
  sh tools/share.sh; [ "$(git -C ../hub.git log --format=%s main)" = one ] || echo BAD sent without being the origin; $g config pathwire.origin true
  (cd ../other && echo more >new && $g add new && $g commit -qm two && $g push -q origin HEAD:main); sh tools/share.sh; sh tools/share.sh
  [ "$(git -C ../hub.git log --format=%s main | tr '\n' ,)" = "Played 1 min in a, 1 change, 1 for Claude,two,one," ] || echo BAD log; [ "$(git -C ../hub.git ls-tree -r --name-only main | tr '\n' ,)" = ".gitignore,new,tools/messages.sh,tools/share.sh,world/a.cfg,world/a.runs/1.run," ] || echo BAD tree
  [ "$(git status --short) $(git log --format=%s -1)" = " M .gitignore private" ] || echo BAD here; git stash -q; $g pull -q --no-rebase --no-edit && [ -f new ] || echo BAD pull
  (cd ../other && $g pull -q && printf '9 said claude "not me" x y\n' >world/a.runs/2.run && echo >>new && $g add -f new world && $g commit -qm three && $g push -q origin HEAD:main); m=$(sh tools/messages.sh)
  case "$m" in *'a "b"; c'*"LEFT OUT  world/a.runs/2.run"*) ;; *) echo "BAD messages: $m" ;; esac; case "$m" in *"not me"*) echo BAD who said it ;; esac
) >"$t/share" 2>&1
if grep -q "1 change" "$t/share" && ! grep -q BAD "$t/share"; then echo "ok     a finished run goes to main by itself, and nothing else does; Claude reads what was said in it, and from nobody else"; else echo "WRONG  sharing a run"; cat "$t/share"; bad=1; fi
want "a flight all over with no holes in the ground" "tryout" " 0 with holes"
exit $bad
