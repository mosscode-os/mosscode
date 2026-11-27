#!/usr/bin/env bash
# Generates the Mosscode fonts (Montserrat with German characters plus the
# LVGL symbols) into components/mc_fonts/src/. Needs Node.js; lv_font_conv is
# fetched with npx. Run it only when sizes or characters change; the output
# is committed, the firmware build does not need Node.js.
set -euo pipefail

cd "$(dirname "$0")"
OUT=../../components/mc_fonts/src
CONV="npx --yes lv_font_conv@1.5.3"

# ASCII, Latin-1 (umlauts, ß, °, §, «»), dashes, quotes, bullet, ellipsis, euro
RANGE="0x20-0x7E,0xA0-0xFF,0x2013,0x2014,0x2018,0x2019,0x201A,0x201C,0x201D,0x201E,0x2022,0x2026,0x20AC"
# LVGL built-in symbols (LV_SYMBOL_*), from Font Awesome 5
SYMS="61441,61448,61451,61452,61453,61457,61459,61461,61465,61468,61473,61478,61479,61480,61502,61507,61512,61515,61516,61517,61521,61522,61523,61524,61543,61544,61550,61552,61553,61556,61559,61560,61561,61563,61587,61589,61636,61637,61639,61641,61664,61671,61674,61683,61724,61732,61787,61931,62016,62017,62018,62019,62020,62087,62099,62212,62189,62810,63426,63650"

for size in 20 28 48; do
    echo "mc_font_$size"
    $CONV --no-compress --no-prefilter --bpp 4 --size "$size" \
        --font src/Montserrat-Medium.ttf -r "$RANGE" \
        --font "src/FontAwesome5-Solid+Brands+Regular.woff" -r "$SYMS" \
        --format lvgl --force-fast-kern-format --lv-font-name "mc_font_$size" \
        -o "$OUT/mc_font_$size.c"
done
