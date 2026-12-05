#!/usr/bin/env bash
# Prepares a microSD card (FAT32, mounted) for the PaperMono: the signed store
# catalog in /store/ and the test books in /books/. Only adds or overwrites
# these files; nothing on the card is deleted.
#
#   tools/sd-card.sh CARD                 catalog from ../spores/dist/
#   tools/sd-card.sh CARD --release       catalog from the latest GitHub release of spores
#   tools/sd-card.sh CARD --catalog DIR   catalog from DIR (index.json, index.json.sig, *.spore)
#
# CARD is the mount point of the card, e.g. /run/media/$USER/SDCARD.
set -euo pipefail

cd "$(dirname "$0")/.."
RELEASE=https://github.com/mosscode-os/spores/releases/latest/download

usage() {
    sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
}

card=${1:-}
[ -n "$card" ] || usage
src=../spores/dist
from_release=0
case "${2:-}" in
"") ;;
--release) from_release=1 ;;
--catalog)
    src=${3:-}
    [ -n "$src" ] || usage
    ;;
*) usage ;;
esac

if [ ! -d "$card" ] || [ ! -w "$card" ]; then
    echo "sd-card: $card is not a writable directory" >&2
    exit 1
fi
if ! mountpoint -q "$card"; then
    echo "sd-card: $card is not a mount point; mount the card and pass its mount point" >&2
    exit 1
fi
fs=$(stat -f -c %T "$card")
case "$fs" in
msdos | vfat | fat) ;;
*) echo "sd-card: warning: file system is $fs, the device reads FAT32" >&2 ;;
esac

tmp=
cleanup() { [ -z "$tmp" ] || rm -r -- "$tmp"; }
trap cleanup EXIT
if [ "$from_release" = 1 ]; then
    tmp=$(mktemp -d)
    echo "catalog: $RELEASE"
    curl -fsSL -o "$tmp/index.json" "$RELEASE/index.json"
    curl -fsSL -o "$tmp/index.json.sig" "$RELEASE/index.json.sig"
    python3 -c 'import json, sys
for a in json.load(open(sys.argv[1]))["apps"]:
    print(a["url"])' "$tmp/index.json" | while read -r url; do
        curl -fsSL -o "$tmp/${url##*/}" "$url"
    done
    src=$tmp
fi
for f in index.json index.json.sig; do
    if [ ! -f "$src/$f" ]; then
        echo "sd-card: $src/$f missing (build the catalog in spores, or use --release)" >&2
        exit 1
    fi
done

# Every package of the catalog must be there with the hash the catalog names;
# the device checks the signature itself.
python3 - "$src" <<'EOF'
import hashlib, json, os, sys
src = sys.argv[1]
bad = 0
for a in json.load(open(os.path.join(src, "index.json")))["apps"]:
    name = a["url"].rsplit("/", 1)[-1]
    path = os.path.join(src, name)
    if not os.path.isfile(path):
        print(f"sd-card: {name} missing", file=sys.stderr); bad = 1; continue
    if hashlib.sha256(open(path, "rb").read()).hexdigest() != a["sha256"]:
        print(f"sd-card: {name} does not match the catalog", file=sys.stderr); bad = 1
sys.exit(bad)
EOF

mkdir -p "$card/store" "$card/books"
cp -- "$src/index.json" "$src/index.json.sig" "$card/store/"
n=0
for f in "$src"/*.spore; do
    cp -- "$f" "$card/store/"
    n=$((n + 1))
done
cp -- test/books/*.txt test/books/*.epub "$card/books/"
sync
echo "store: $n packages and the signed catalog in $card/store/"
echo "books: $(ls "$card/books" | wc -l) files in $card/books/"
df -h "$card" | tail -1
