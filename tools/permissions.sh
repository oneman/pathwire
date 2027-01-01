#!/bin/sh
# Lets whoever is sitting at this computer use pathwire_drm, without being root: read the keyboards, mice and gamepads
# that are plugged in now (/dev/hidraw*), and draw on the screen (/dev/dri/card*).
#
#   tools/permissions.sh          put the rules in, and use them at once. Asks for your password
#   tools/permissions.sh --show   only say what they would be
#   tools/permissions.sh --undo   take them out again
#
# Run it once more after you buy another keyboard: each device is let in by its own make and model, and no others are.
# Mind what it means: any program that you run can then read what is typed on that keyboard, in any window, passwords too.
# To everybody who is not sitting here the devices stay shut, and when you log out they are shut to you as well.
set -e
rules=/etc/udev/rules.d/70-pathwire.rules                 # before 73, where udev hands out what is tagged uaccess
case "$1" in ''|--show|--undo) ;; *) sed -n '2,/^set/s/^# \{0,1\}//p' "$0"; exit 2 ;; esac

kind() { # what is /sys/class/hidraw/$1? Its own description of itself begins each part with: usage page 1, usage, collection
  d=$(od -An -v -tx1 "/sys/class/hidraw/$1/device/report_descriptor" 2>/dev/null | tr -s ' \n' ' '); k=
  case "$d" in *' 05 01 09 06 a1 '*|*' 05 01 09 07 a1 '*) k="$k keyboard" ;; esac
  case "$d" in *' 05 01 09 02 a1 '*|*' 05 01 09 01 a1 '*) k="$k mouse" ;; esac
  case "$d" in *' 05 01 09 04 a1 '*|*' 05 01 09 05 a1 '*) k="$k gamepad" ;; esac
  echo "$k"
}
each() { # every one of those: hidraw number, id as udev has it, what it is, its name
  for h in /sys/class/hidraw/hidraw*; do
    [ -e "$h" ] || continue
    n=${h##*/}; k=$(kind "$n"); [ "$k" ] || continue
    id=$(sed -n 's/^HID_ID=//p' "$h/device/uevent"); name=$(sed -n 's/^HID_NAME=//p' "$h/device/uevent" | tr -cd 'A-Za-z0-9 ._()-')
    b=${id%%:*}; v=${id#*:}; p=${v#*:}; v=${v%%:*}
    printf '%s|%s:%s:%s|%s|%s\n' "$n" "$(up "$b")" "$(up "$v")" "$(up "$p")" "${k# }" "$name"
  done
}
up() { printf %s "$1" | tr a-f A-F | sed 's/.*\(....\)$/\1/'; }
make_rules() {
  echo '# put here by tools/permissions.sh of pathwire; its --undo takes this away'
  echo '# the screen, for whoever sits at it'
  echo 'SUBSYSTEM=="drm", KERNEL=="card[0-9]*", TAG+="uaccess"'
  echo '# keyboards, mice and gamepads, each by its make and model'
  { [ ! -r $rules ] || grep '^KERNEL=="hidraw' $rules; each | while IFS='|' read -r n id k name; do echo "KERNEL==\"hidraw*\", KERNELS==\"$id.*\", TAG+=\"uaccess\""; done; } | sort -u
}

[ "$1" != --show ] || { each | while IFS='|' read -r n id k name; do echo "$n  $k  $name"; done; echo; echo "$rules:"; make_rules; exit; }
if [ "$(id -u)" != 0 ]; then command -v sudo >/dev/null || { echo "run this as root"; exit 1; }; exec sudo -- "$0" "$@"; fi
now() { udevadm control --reload; udevadm trigger --action=change --subsystem-match=hidraw --subsystem-match=drm; udevadm settle; }

if [ "$1" = --undo ]; then
  rm -f $rules; now
  for h in /dev/hidraw*; do                                # shut again, but for what some other rule lets you use
    [ -e "$h" ] || continue; udevadm info --query=property --name="$h" | grep -q '^CURRENT_TAGS=.*:uaccess:' || setfacl -b "$h"
  done
  echo "taken out: $rules"; exit
fi
new=$(make_rules); mkdir -p /etc/udev/rules.d; printf '%s\n' "$new" >$rules; chmod 644 $rules; now; echo "written: $rules"

# and did it work?
who=${SUDO_USER:-root}; [ "$who" != root ] || { echo "run it with sudo, or as yourself, and it says here what you can use now"; exit; }
can() { su -s /bin/sh -c "test -r $1" "$who"; }
bad=0; list=$(each); [ "$list" ] || { echo "no keyboard, mouse or gamepad on hidraw here"; bad=1; }
for c in /dev/dri/card*; do [ ! -e "$c" ] || if can "$c"; then echo "ok   $c  screen"; else echo "no   $c  screen"; bad=1; fi; done
while IFS='|' read -r n id k name; do [ "$n" ] || continue; if can "/dev/$n"; then echo "ok   /dev/$n  $k  $name"; else echo "no   /dev/$n  $k  $name"; bad=1; fi; done <<EOF
$list
EOF
if [ $bad = 0 ]; then echo "$who can use all of it. Now: Ctrl Alt F3, log in, and ./pathwire_drm"
else echo "$who cannot use all of it yet. These go to whoever is logged in at the computer itself, not from afar: log in there, and look with ./pathwire_drm --check"; fi
exit $bad
