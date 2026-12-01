# L6: built-in reader (C++). Talks to the OS only through the gate; the book
# engine is FreeInkBook (third_party/freeinkbook), the book fonts are cut-down
# IBM Plex Serif (fonts/, tools/fonts/gen_book_fonts.sh).
set(READER_SRCS app_reader.cpp reader_texts.c fonts/book_serif_regular.c fonts/book_serif_italic.c
    fonts/book_serif_bold.c fonts/book_serif_bolditalic.c)
if(ESP_PLATFORM)
  idf_component_register(SRCS ${READER_SRCS}
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate freeinkbook)
  target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
else()
  add_library(app_reader STATIC ${READER_SRCS})
  target_include_directories(app_reader PUBLIC include)
  target_link_libraries(app_reader PUBLIC mc_gate PRIVATE freeinkbook)
  set_target_properties(app_reader PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
endif()
