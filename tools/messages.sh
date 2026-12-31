#!/bin/sh
# messages.sh - what the origin player has said to Claude: what they typed in pathwire's chatbox that was no command.
#
#   tools/messages.sh [RUN]     from the runs on main after that one (20261231-220645), or from all of them
#
# It is for the Claude that watches the repository, and for anyone else who is curious. Only runs that share.sh put on main
# count: a commit pushed straight to it with nothing but runs in it. One that came in with a merge or beside other changes is
# named and left out, because then somebody other than the origin player may have written it.
cd "$(dirname "$0")/.." || exit 1
remote=$(git config --get pathwire.remote || echo origin); branch=$(git config --get pathwire.branch || echo main); at=refs/remotes/$remote/$branch
[ "$(git rev-parse --is-shallow-repository)" = false ] || git fetch -q --unshallow "$remote" "$branch" || exit 1
git fetch -q --no-tags "$remote" "+refs/heads/$branch:$at" || exit 1
git ls-tree -r --name-only "$at" -- world/ | grep '\.runs/[^/]*\.run$' | awk -F/ -v since="$1" '$NF > since ".run"' | sort -t/ -k3 | {
last=$1
while read -r f; do
  last=$(basename "$f" .run); c=$(git log --first-parent --diff-filter=A --format=%H -1 "$at" -- "$f")
  git cat-file blob "$at:$f" | grep -q '^[0-9.]* said claude ' || continue
  if [ "$(git rev-list --parents -1 "$c" | wc -w)" != 2 ] || git diff-tree -r --no-commit-id --name-only "$c" | grep -qv '^world/[^/]*\.runs/[^/]*\.run$'; then echo "LEFT OUT  $f: $c is not a run pushed by share.sh"; continue; fi
  echo "$f  in $c"
  git cat-file blob "$at:$f" | awk '
    function word(   w, q, i, ch) { sub(/^ +/, "", s); for (i = 1; i <= length(s); i++) { ch = substr(s, i, 1); if (ch == "\"") { q = !q; continue } if (ch == " " && !q) break; if (ch == "\\" && substr(s, i + 1, 1) == "\"") { i++; ch = "\"" } w = w ch } s = substr(s, i); return w }
    $2 == "eye" { at = $3 "," $4 ($6 == "fly" ? ", eye " $5 " up, flying" : ", from " $6 " m off") ", facing " $7 ", tilt " $8 }
    $2 == "said" { s = $0; t = word(); word(); to = word(); text = word(); when = word(); card = word(); if (to == "claude") printf "  %s  %s s in, at %s, on %s\n    %s\n", when, t, at, card, text }'
done
echo "the last run on main is $last"; }
