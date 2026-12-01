# FreeInkBook (MIT, vendored from freeink-sdk-mono, see README.md): EPUB/TXT
# reading engine for the built-in reader. Third-party code: built without our
# warning flags.
set(FIB_SRCS
    src/FreeInkBook.cpp src/BookCatalog.cpp src/epub/ZipCatalog.cpp src/epub/XmlSax.cpp
    src/epub/PackageParsers.cpp src/epub/ImageProbe.cpp src/text/EntityFilter.cpp src/text/Hyphenator.cpp
    src/css/Css.cpp src/layout/ChapterLayout.cpp src/cache/PageCache.cpp src/render/ImageRenderer.cpp
    src/render/TtfFont.cpp src/render/PageRenderer.cpp
    src/vendor/miniz_impl.c src/vendor/expat_xmlparse.c src/vendor/expat_xmlrole.c src/vendor/expat_xmltok.c
    src/vendor/unibreak_impl.c src/vendor/pngle_impl.c src/vendor/tjpgd_impl.c)
set(FIB_INCS include third_party/expat third_party/miniz third_party/libunibreak third_party/pngle
    third_party/tjpgd third_party/stb)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${FIB_SRCS} INCLUDE_DIRS ${FIB_INCS})
  target_compile_options(${COMPONENT_LIB} PRIVATE -w)
  target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
else()
  add_library(freeinkbook STATIC ${FIB_SRCS})
  target_include_directories(freeinkbook SYSTEM PUBLIC ${FIB_INCS})
  target_compile_options(freeinkbook PRIVATE -w)
  set_target_properties(freeinkbook PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
endif()
