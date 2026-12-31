#!/bin/sh
# share.sh - put the origin player's runs on GitHub: one commit on top of the newest main, and a push. pathwire runs it when
# a run is over, and again at the next start in case that did not work. Its last line is what pathwire says.
#
# It does not touch your branch, your index or your files, and pushes none of your other commits. world/*.runs/ is git-ignored,
# so when you pull, git may lay the pushed runs over the ones you have here; they are the same.
cd "$(dirname "$0")/.." || exit 1
say() { echo "$1"; exit "${2:-0}"; }
[ "$(git config --type=bool --get pathwire.origin)" = true ] || say "you are not the origin player in this clone, so nothing was sent" 1
[ -z "$(git rev-parse --show-prefix)" ] || say "nothing was sent: this is a folder inside another git repository" 1
remote=$(git config --get pathwire.remote || echo origin); branch=$(git config --get pathwire.branch || echo main); at=refs/remotes/$remote/$branch
export GIT_TERMINAL_PROMPT=0 GIT_INDEX_FILE="$(git rev-parse --absolute-git-dir)/pathwire-index"
[ -n "$GIT_SSH_COMMAND$(git config --get core.sshCommand)" ] || export GIT_SSH_COMMAND="ssh -o BatchMode=yes"      # there is nobody to type a password
t=$(mktemp -d) || exit 1; trap 'rm -rf "$t"; rm -f "$GIT_INDEX_FILE"' EXIT

new() {   # the finished runs that main has not got, and never had, of the worlds it has
  git ls-tree -r --name-only "$at" -- world/ 2>/dev/null >"$t/there"
  for f in world/*.runs/*.run; do
    [ -f "$f" ] && grep -qxF "${f%.runs/*}.cfg" "$t/there" && ! grep -qxF "$f" "$t/there" && [ -z "$(git rev-list -1 "$at" -- "$f")" ] && echo "$f"
  done
}
why() { grep -v '^hint:' "$t/err" | grep -m1 . | cut -c1-160; }

git rev-parse -q --verify "$at" >/dev/null && [ -z "$(new)" ] && exit 0
for try in 1 2 3 4; do
  timeout 60 git fetch -q --no-tags --no-auto-gc "$remote" "+refs/heads/$branch:$at" 2>"$t/err" || say "not on GitHub yet, but safe here, and goes with the next run: $(why)" 1
  new >"$t/new"; n=$(grep -c . "$t/new"); [ "$n" -gt 0 ] || exit 0
  git read-tree "$at" && while read -r f; do git update-index --add --cacheinfo "100644,$(git hash-object -w -- "$f"),$f"; done <"$t/new"
  tr '\n' '\0' <"$t/new" | xargs -0 awk '
    FNR == 1 { s += l; l = 0; w = FILENAME; sub(/.*world\//, "", w); sub(/\.runs\/.*/, "", w); if (!(w in had)) { had[w]; in_ = in_ (in_ ? " and " : "") w } }
    /^[0-9.]+ / { l = $1; if ($2 == "savepoint" && NF > 2) { name = $0; sub(/^[^ ]+ savepoint /, "", name); gsub(/"/, "", name) } else if ($2 == "said") m += $3 == "claude"; else if ($2 !~ /^(eye|sun|savepoint)$/) c++ }
    END { s += l; printf "%s in %s, %d change%s%s%s\n", s < 60 ? int(s) " s" : int(s / 60) " min", in_, c, c == 1 ? "" : "s", m ? ", " m " for Claude" : "", name ? ": " name : "" }' >"$t/msg"
  { printf 'Played '; cat "$t/msg"; } >"$t/commit"
  commit=$(git commit-tree "$(git write-tree)" -p "$at" -F "$t/commit" 2>"$t/err") || say "safe here, but git would not commit it: $(why)" 1
  timeout 90 git push -q --no-verify "$remote" "$commit:refs/heads/$branch" 2>"$t/err" && say "$([ "$n" = 1 ] && echo "this run is" || echo "$n runs are") on GitHub now ($(git rev-parse --short "$commit")): $(cat "$t/msg")"
  grep -Eq 'non-fast-forward|fetch first|cannot lock ref|stale info' "$t/err" || break                                # somebody else was quicker: again, on top of that
done
say "not on GitHub yet, but safe here, and goes with the next run: $(why)" 1
