#!/usr/bin/env bash
# Install the presets scripts/import_evoke.py made (build/evoke_presets/<folder>/*.json) on the Move as Spectral
# banks, one bank per Evoke folder:
#   /data/UserData/schwung/tinyvoice-banks/spectral/<folder>/
#
#   bash scripts/deploy_evoke_presets.sh [host]        (default move.local; MOVE_USER ableton)
#
# Order: upload to a staging folder, checksum it against the local files, then copy into place (a rollback copy
# of the banks that were there is kept first). Banks and files of your own there are left alone. TinyVoice reads
# its banks when it loads: remove and add the module again, or restart Schwung. The presets are converted from
# your own Evoke installation: keep them on your machine and your Move.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST="${1:-${MOVE_HOST:-move.local}}"
USER_="${MOVE_USER:-ableton}"
SRC="$ROOT/build/evoke_presets"
DST=/data/UserData/schwung/tinyvoice-banks/spectral
STAGE=/data/UserData/tinyvoice-ev-presets-staging
RB=/data/UserData/tinyvoice-ev-presets-rollback
SSH="ssh -o ConnectTimeout=8 $USER_@$HOST"

[ -d "$SRC" ] || { echo "no $SRC: run scripts/import_evoke.py first"; exit 1; }
sums='find . -type f -name "*.json" -exec md5sum {} \;'       # BusyBox on the Move; the names have spaces
norm() { sed -E 's/^([0-9a-f]+) [ *]/\1  /' | LC_ALL=C sort; }
want=$(cd "$SRC" && eval "$sums" | norm)
echo "$(echo "$want" | wc -l) presets in $(find "$SRC" -mindepth 1 -maxdepth 1 -type d | wc -l) banks to install on $HOST"

# the engine lists at most 16 banks of your own: say so before adding more than that
there=$($SSH "mkdir -p '$DST' && ls -1 '$DST'")
total=$( { echo "$there"; ls -1 "$SRC"; } | grep -v '^$' | LC_ALL=C sort -u | wc -l)
[ "$total" -le 16 ] || { echo "that would make $total Spectral banks; TinyVoice lists 16. Remove some first. Nothing installed."; exit 1; }

$SSH "rm -rf '$RB' '$STAGE' && mkdir -p '$RB' '$STAGE' && cp -rp '$DST'/. '$RB'/"
tar -C "$SRC" -cf - . | $SSH "tar -C '$STAGE' -xf -"
got=$($SSH "cd '$STAGE' && $sums" | norm)
[ "$want" = "$got" ] || { echo "staging checksums differ: nothing installed"; exit 1; }
$SSH "cp -rf '$STAGE'/. '$DST'/ && rm -rf '$STAGE'"
got=$($SSH "cd '$DST' && $sums" | norm)
missing=$(LC_ALL=C comm -23 <(echo "$want") <(echo "$got") | wc -l)
[ "$missing" -eq 0 ] || { echo "$missing installed file(s) differ: the previous banks are in $RB"; exit 1; }
echo "installed. On the Move: reload TinyVoice, then Spectral > Bank picks the folder and Presets lists it."
