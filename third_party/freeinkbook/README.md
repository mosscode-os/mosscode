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
  public domain), hyphenation patterns (see `third_party/hyphen-patterns/LICENSE`).
- Taken: `include/`, `src/`, the libraries above. Left out: tests, fixtures,
  tools and the Arabic shaping tables' sources.
- Local changes: none so far. Mark any with a comment `Mosscode:` and list
  them here.
