# FreeInkBook (vendored)

EPUB and plain-text reading engine of the FreeInk SDK: streaming EPUB
container, CSS subset, UAX #14 line breaking, hyphenation, pagination with a
page cache, TrueType rendering (stb_truetype), images. Freestanding C++17,
memory only from caller-supplied arenas. Used by the built-in reader
(`apps/app_reader`).

- Upstream: https://github.com/MarsTechHAN/freeink-sdk-mono, `libs/book/FreeInkBook`,
  commit `f5518c7a39d3956dbc9d43be508bf9edae8f222d` (12.08.2026)
- License: MIT (`LICENSE`, `NOTICE`); bundled libraries keep theirs:
  expat (MIT, `third_party/expat/COPYING`), miniz (MIT), libunibreak (zlib),
  pngle (MIT), TJpgDec (permissive, see `tjpgd.c`), stb_truetype (MIT or
  public domain), hyphenation patterns: English (see `third_party/hyphen-patterns/LICENSE`), German
  2006 orthography from hyph-utf8 (MIT, `third_party/hyphen-patterns/LICENSE-de-1996`).
- Taken: `include/`, `src/`, the libraries above. Left out: tests, fixtures,
  tools and the Arabic shaping tables' sources.
- Added here: `tools/hyphc.py` (pattern compiler, from upstream `tools/`) and the
  German patterns, compiled to `include/text/hyph_de_1996.h`
  (`python3 tools/hyphc.py third_party/hyphen-patterns/hyph-de-1996.pat.txt include/text/hyph_de_1996.h`).
- Local changes: none so far. Mark any with a comment `Mosscode:` and list
  them here.
