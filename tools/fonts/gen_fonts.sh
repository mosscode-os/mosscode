#!/usr/bin/env bash
# Generates the Mosscode fonts (IBM Plex Sans/Mono with German characters plus
# the LVGL symbols) into components/mc_fonts/src/. Needs Node.js; lv_font_conv is
# fetched with npx. Run it only when sizes or characters change; the output
# is committed, the firmware build does not need Node.js.
set -euo pipefail

cd "$(dirname "$0")"
OUT=../../components/mc_fonts/src
CONV="npx --yes lv_font_conv@1.5.3"

# ASCII, Latin-1 (umlauts, ß, °, §, «»), dashes, quotes, bullet, ellipsis, euro,
# arrows, minus sign
RANGE="0x20-0x7E,0xA0-0xFF,0x2013,0x2014,0x2018,0x2019,0x201A,0x201C,0x201D,0x201E,0x2022,0x2026,0x20AC,0x2190-0x2193,0x2212"
# LVGL built-in symbols (LV_SYMBOL_*), from Font Awesome 5
SYMS="61441,61448,61451,61452,61453,61457,61459,61461,61465,61468,61473,61478,61479,61480,61502,61507,61512,61515,61516,61517,61521,61522,61523,61524,61543,61544,61550,61552,61553,61556,61559,61560,61561,61563,61587,61589,61636,61637,61639,61641,61664,61671,61674,61683,61724,61732,61787,61931,62016,62017,62018,62019,62020,62087,62099,62212,62189,62810,63426,63650"

# Text font (sans) and the font for numbers, status bar and big display (mono).
SANS=src/IBMPlexSans-Medium.ttf
MONO=src/IBMPlexMono-Medium.ttf

gen() { # name, font file, size
    echo "$1"
    $CONV --no-compress --no-prefilter --bpp 4 --size "$3" \
        --font "$2" -r "$RANGE" \
        --font "src/FontAwesome5-Solid+Brands+Regular.woff" -r "$SYMS" \
        --format lvgl --force-fast-kern-format --lv-font-name "$1" \
        -o "$OUT/$1.c"
    # Text fonts stay writable: a language pack hangs its glyphs on them as
    # fallback (mc_display_font_extend).
    sed -i "s/^const lv_font_t $1 = {/lv_font_t $1 = { \/* not const: language packs add a fallback *\//" "$OUT/$1.c"
}

# Extra symbols for the round app icons and rows (Font Awesome 5): clock, book,
# sliders, broadcast tower, smile, comment, user, hashtag, paper plane,
# search, seedling, leaf, info, trash, star, lock, lightbulb, moon.
ICONS="$SYMS,61463,61485,61918,62745,61720,61557,61447,62098,61912,61442,62680,61548,61530,61944,61445,61475,61675,61830"
# Digits for the big clocks (home card, standby screen).
DIGITS="0x20,0x2D,0x30-0x3A"

# Only the Font Awesome symbols, for the round icons.
gen_icons() { # name, size
    echo "$1"
    $CONV --no-compress --no-prefilter --bpp 4 --size "$2" \
        --font "src/FontAwesome5-Solid+Brands+Regular.woff" -r "$ICONS" \
        --format lvgl --force-fast-kern-format --lv-font-name "$1" \
        -o "$OUT/$1.c"
}

# Only digits and the colon, for big clocks.
gen_digits() { # name, font file, size
    echo "$1"
    $CONV --no-compress --no-prefilter --bpp 4 --size "$3" \
        --font "$2" -r "$DIGITS" \
        --format lvgl --force-fast-kern-format --lv-font-name "$1" \
        -o "$OUT/$1.c"
}

gen mc_font_16 "$SANS" 16
gen mc_font_20 "$SANS" 20
gen mc_font_28 "$SANS" 28
gen mc_font_mono_20 "$MONO" 20
gen mc_font_mono_48 "$MONO" 48
gen_icons mc_font_icons_20 20
gen_icons mc_font_icons_32 32
gen_digits mc_font_mono_72 "$MONO" 72
gen_digits mc_font_mono_120 "$MONO" 120
