# Font sources

| File | Font | Source | License |
| --- | --- | --- | --- |
| `IBMPlexSans-Medium.ttf` | IBM Plex Sans Medium, Copyright 2017 IBM Corp. | https://github.com/IBM/plex (`packages/plex-sans/fonts/complete/ttf`) | SIL Open Font License 1.1, Reserved Font Name "Plex" (`IBMPlex-LICENSE.txt`) |
| `IBMPlexMono-Medium.ttf` | IBM Plex Mono Medium, Copyright 2017 IBM Corp. | https://github.com/IBM/plex (`packages/plex-mono/fonts/complete/ttf`) | SIL Open Font License 1.1, Reserved Font Name "Plex" (`IBMPlex-LICENSE.txt`) |
| `IBMPlexSerif-Text.ttf`, `-TextItalic.ttf`, `-Bold.ttf`, `-BoldItalic.ttf` | IBM Plex Serif, Copyright 2017 IBM Corp. | https://github.com/IBM/plex (`packages/plex-serif/fonts/complete/ttf`) | SIL Open Font License 1.1, Reserved Font Name "Plex" (`IBMPlex-LICENSE.txt`) |
| `FontAwesome5-Solid+Brands+Regular.woff` | Font Awesome 5 Free (https://fontawesome.com), as used by LVGL v8.3.11 for its symbols | https://github.com/lvgl/lvgl (`scripts/built_in_font`, tag v8.3.11) | SIL Open Font License 1.1 (fonts) |

The files in `components/mc_fonts/src/` are converted subsets of these fonts
(bitmaps for LVGL) and stay under the same licenses. Because "Plex" is a
Reserved Font Name, the converted fonts are called `mc_font_*`, not Plex.
The reader's book fonts in `apps/app_reader/fonts/` (`tools/fonts/gen_book_fonts.sh`)
are cut-down TrueType files of Plex Serif, renamed "Mosscode Book" for the same
reason.
