/*
 * Reader: EPUB and plain-text books from the card's books folder.
 *
 * The FreeInkBook engine (third_party/freeinkbook, MIT) parses the book,
 * sets each chapter once into a page cache in the app's data folder and
 * draws pages in Mosscode Book (cut-down IBM Plex Serif) into a 1-bit frame,
 * which goes to the canvas in page mode: turning a page is a partial refresh,
 * every few pages the OS refreshes fully.
 *
 * Reading: a tap on the right two thirds turns forward, on the left third
 * back, along the top edge it opens the menu (contents, text size, book
 * list). The position in every book is kept (chapter and character, so it
 * survives a change of text size), and the last book opens again.
 */
#include <stdio.h>
#include <string.h>

#include <new>

#include "app_reader.h"
#include "reader_texts.h"

#include "FreeInkBook.h"
#include "cache/PageCache.h"
#include "css/Css.h"
#include "layout/ChapterLayout.h"
#include "render/PageRenderer.h"
#include "render/TtfFont.h"
#include "text/Hyphenator.h"
#include "text/hyph_de_1996.h"
#include "text/hyph_en_us.h"

extern "C" {
extern const uint8_t book_serif_regular[], book_serif_italic[], book_serif_bold[], book_serif_bolditalic[];
extern const size_t book_serif_regular_len, book_serif_italic_len, book_serif_bold_len, book_serif_bolditalic_len;
}

using namespace freeink::book;

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &reader_texts, T_##id)

extern "C" const mc_app_manifest_t app_reader_manifest = {
    .id = "os.mosscode.reader",
    .name = "Leser",
    .version = "0.1.0",
    .caps = MC_CAP_SD | MC_CAP_CANVAS | MC_CAP_EPD_REFRESH,
    .psram_kib = 2048,
    .internal_kib = 0,
    .stack_kib = 16,
    .icon = MC_ICON_BOOK,
    .texts = &reader_texts,
    .name_text = T_TITLE,
    .data_kib = 0, /* page caches; built in, no limit */
};

namespace {

constexpr int W = MC_GATE_CANVAS_W;
constexpr int H = MC_GATE_CANVAS_H;
constexpr int ROW_BYTES = W / 8;  // 1-bit frame, set = white
constexpr int MENU_EDGE = 90;     // a tap above this opens the menu
constexpr int FOOTER_PX = 15;
constexpr int MAX_BOOKS = 24;
constexpr int MAX_TOC = 40;
constexpr uint32_t FONT_FP = 0x4D42'0001;  // "MB" v1: bump when the book fonts change
constexpr uint16_t SIZES[4] = {17, 20, 23, 27};

/* Arenas, all from the app's PSRAM quota. */
constexpr size_t BOOK_BYTES = 512 * 1024;    // open book: catalog, spine, TOC, CSS
constexpr size_t SCRATCH_BYTES = 320 * 1024; // layout and page decode
constexpr size_t BUILD_BYTES = 64 * 1024;    // page index while a chapter is set
constexpr size_t INDEX_BYTES = 96 * 1024;    // page index of the open chapter
constexpr size_t GLYPH_BYTES = 96 * 1024;    // glyph cache, one per face
constexpr size_t READ_CACHE = 16 * 1024;     // last block read from the card

const char *status_text(BookStatus s)
{
    return bookStatusName(s);
}

uint32_t fnv(const void *data, size_t len, uint32_t h = 2166136261u)
{
    const uint8_t *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    if (n < m) {
        return false;
    }
    for (size_t i = 0; i < m; i++) {
        char c = s[n - m + i];
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if (c != suffix[i]) {
            return false;
        }
    }
    return true;
}

/* ---- storage adapters ------------------------------------------------------ */

/* The book file in the books folder, read through the gate with a small
 * block cache (layout reads in small pieces). */
class GateSource : public BookSource {
 public:
    bool open(const char *name, uint8_t *cache)
    {
        snprintf(name_, sizeof(name_), "%s", name);
        cache_ = cache;
        cached_ = 0;
        uint32_t size = 0;
        if (mc_gate_fs_size(s_app, MC_FS_AREA_BOOKS, name_, &size) != MC_OK) {
            return false;
        }
        size_ = size;
        return true;
    }

    int32_t readAt(uint64_t offset, void *dst, uint32_t len) override
    {
        if (offset >= size_) {
            return 0;
        }
        if (offset + len > size_) {
            len = (uint32_t)(size_ - offset);
        }
        uint8_t *out = static_cast<uint8_t *>(dst);
        uint32_t done = 0;
        while (done < len) {
            uint64_t at = offset + done;
            if (cached_ && at >= base_ && at < base_ + cached_) {
                uint32_t n = (uint32_t)(base_ + cached_ - at);
                n = n < len - done ? n : len - done;
                memcpy(out + done, cache_ + (at - base_), n);
                done += n;
                continue;
            }
            size_t got = 0;
            if (len - done >= READ_CACHE) { /* large read: straight into the target */
                if (mc_gate_fs_read(s_app, MC_FS_AREA_BOOKS, name_, (uint32_t)at, out + done, len - done, &got) !=
                    MC_OK) {
                    return -1;
                }
                return (int32_t)(done + got);
            }
            if (mc_gate_fs_read(s_app, MC_FS_AREA_BOOKS, name_, (uint32_t)at, cache_, READ_CACHE, &got) != MC_OK) {
                return -1;
            }
            if (got == 0) {
                break;
            }
            base_ = at;
            cached_ = (uint32_t)got;
        }
        return (int32_t)done;
    }

    uint64_t size() const override { return size_; }

 private:
    char name_[MC_FS_FILE_NAME_MAX] = "";
    uint64_t size_ = 0;
    uint8_t *cache_ = nullptr;
    uint64_t base_ = 0;
    uint32_t cached_ = 0;
};

/* Page caches in the app's data folder: "<book key>-<engine name>". Writes go
 * through a gate file writer (the new file replaces the old one only when
 * complete), buffered in pieces of WRITE_BUF. */
class GateCache : public CacheStorage {
 public:
    void setBook(uint32_t key) { snprintf(prefix_, sizeof(prefix_), "%08lx-", (unsigned long)key); }

    bool exists(const char *name) override { return fileSize(name) >= 0; }

    bool remove(const char *name) override
    {
        char path[MC_FS_FILE_NAME_MAX];
        return full(name, path) && mc_gate_fs_remove(s_app, path) == MC_OK;
    }

    int64_t fileSize(const char *name) override
    {
        char path[MC_FS_FILE_NAME_MAX];
        uint32_t size = 0;
        if (!full(name, path) || mc_gate_fs_size(s_app, MC_FS_AREA_DATA, path, &size) != MC_OK) {
            return -1;
        }
        return size;
    }

    int32_t readAt(const char *name, uint32_t offset, void *dst, uint32_t len) override
    {
        char path[MC_FS_FILE_NAME_MAX];
        size_t got = 0;
        if (!full(name, path) || mc_gate_fs_read(s_app, MC_FS_AREA_DATA, path, offset, dst, len, &got) != MC_OK) {
            return -1;
        }
        return (int32_t)got;
    }

    bool beginWrite(const char *name) override
    {
        char path[MC_FS_FILE_NAME_MAX];
        abort(); /* the engine may leave one open after a failed write */
        used_ = 0;
        failed_ = false;
        return full(name, path) && mc_gate_fs_writer_open(s_app, path, &handle_) == MC_OK;
    }

    bool write(const void *data, uint32_t len) override
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        while (len && !failed_) {
            uint32_t n = WRITE_BUF - used_ < len ? WRITE_BUF - used_ : len;
            memcpy(buf_ + used_, p, n);
            used_ += n;
            p += n;
            len -= n;
            if (used_ == WRITE_BUF) {
                failed_ = !flush();
            }
        }
        return !failed_;
    }

    bool endWrite() override
    {
        if (!handle_) {
            return false;
        }
        bool ok = !failed_ && flush();
        bool closed = mc_gate_fs_writer_close(s_app, handle_, ok) == MC_OK;
        handle_ = 0;
        return ok && closed;
    }

    /* Throws away a file being written (a chapter that could not be set). */
    void abort()
    {
        if (handle_) {
            mc_gate_fs_writer_close(s_app, handle_, false);
            handle_ = 0;
        }
        used_ = 0;
    }

 private:
    static constexpr uint32_t WRITE_BUF = 4096;

    bool full(const char *name, char out[MC_FS_FILE_NAME_MAX])
    {
        int n = snprintf(out, MC_FS_FILE_NAME_MAX, "%s%s", prefix_, name);
        return n > 0 && n < MC_FS_FILE_NAME_MAX;
    }

    bool flush()
    {
        bool ok = used_ == 0 || mc_gate_fs_writer_append(s_app, handle_, buf_, used_) == MC_OK;
        used_ = 0;
        return ok;
    }

    char prefix_[12] = "";
    uint32_t handle_ = 0;
    uint8_t buf_[WRITE_BUF];
    uint32_t used_ = 0;
    bool failed_ = false;
};

/* Reading position of a book, kept in the app's key/value store. */
struct Progress {
    uint16_t spine;
    uint8_t percent;
    uint8_t reserved;
    uint32_t charStart;
};

void progress_key(uint32_t book, char out[12])
{
    snprintf(out, 12, "p%08lx", (unsigned long)book);
}

bool load_progress(uint32_t book, Progress *out)
{
    char key[12];
    progress_key(book, key);
    size_t len = sizeof(*out);
    return mc_gate_kv_get(s_app, key, out, &len) == MC_OK && len == sizeof(*out);
}

/* Which page caches exist: per book its cache generation and chapter count,
 * so a book's caches can be removed by name once the book is gone. */
struct CacheEntry {
    uint32_t book;
    uint32_t gen;
    uint16_t spines;
    uint16_t reserved;
};
constexpr int MAX_CACHED = 32;

int load_caches(CacheEntry *out)
{
    size_t len = sizeof(CacheEntry) * MAX_CACHED;
    if (mc_gate_kv_get(s_app, "caches", out, &len) != MC_OK || len % sizeof(CacheEntry)) {
        return 0;
    }
    return (int)(len / sizeof(CacheEntry));
}

void save_caches(const CacheEntry *e, int n)
{
    mc_gate_kv_set(s_app, "caches", e, sizeof(CacheEntry) * (size_t)n);
}

/* ---- the reader ------------------------------------------------------------ */

class Reader {
 public:
    mc_err_t run();
    ~Reader()
    {
        for (int i = 0; i < nBlocks_; i++) {
            mc_gate_mem_free(s_app, blocks_[i]);
        }
    }

 private:
    enum class Screen { Library, Reading, Menu };

    /* memory */
    bool allocate();
    uint8_t *take(size_t n);
    /* screens */
    void clear();
    mc_ui_id_t add(mc_ui_id_t parent, mc_ui_kind_t kind, const char *text);
    void showLibrary(const char *message = nullptr);
    void showMenu();
    void showReading();
    /* books */
    bool openBook(const char *name);
    void closeBook();
    void layoutParams();
    uint32_t generation() const;
    void dropCaches(uint32_t gen);
    void dropBookCaches(const CacheEntry &e);
    void rememberCaches();
    void purgeMissing(const uint32_t *present, int n);
    bool openChapter(uint16_t spine);
    bool goTo(uint16_t spine, uint32_t charStart);
    void turn(int dir);
    void render();
    void message(const char *text);
    void saveProgress();
    uint8_t percent() const;
    void tocJump(size_t i);
    /* drawing */
    void drawLine(const char *text, int x, int baseline, uint16_t size);
    void present();

    void *blocks_[12];
    int nBlocks_ = 0;

    /* engine state */
    Arena book_, scratch_, build_, index_, glyphs_[4];
    uint8_t *frame_ = nullptr;   // 1-bit, W x H
    uint8_t *strip_ = nullptr;   // 2-bit rows for the canvas
    uint8_t *readCache_ = nullptr;
    TtfFont faces_[4];
    FontChain fonts_;
    Hyphenator hyphEn_, hyphDe_;
    GateSource source_;
    GateCache cache_;
    Book epub_;
    CssStylesheet css_{};
    bool hasCss_ = false;
    LayoutParams params_{};
    PageCacheReader chapter_;

    /* book state */
    bool open_ = false;
    bool isEpub_ = false;
    char file_[MC_FS_FILE_NAME_MAX] = "";
    char title_[96] = "";
    uint32_t bookKey_ = 0;
    uint16_t spineCount_ = 0;
    uint32_t *spineBytes_ = nullptr; // size of each spine item, for the percentage
    uint64_t totalBytes_ = 0;
    uint16_t spine_ = 0;
    uint32_t page_ = 0;
    uint8_t size_ = 1;

    /* screen state */
    Screen screen_ = Screen::Library;
    mc_ui_id_t root_[MAX_TOC + 16];
    int nRoot_ = 0;
    char names_[MAX_BOOKS][MC_FS_FILE_NAME_MAX];
    mc_ui_id_t bookRows_[MAX_BOOKS];
    int nBooks_ = 0;
    mc_ui_id_t tocRows_[MAX_TOC];
    uint16_t tocIndex_[MAX_TOC];
    int nToc_ = 0;
    mc_ui_id_t continue_ = 0, library_ = 0, sizeChoice_ = 0;
};

uint8_t *Reader::take(size_t n)
{
    if (nBlocks_ == (int)(sizeof(blocks_) / sizeof(blocks_[0]))) {
        return nullptr;
    }
    void *p = mc_gate_mem_alloc(s_app, MC_GATE_MEM_PSRAM, n);
    if (p) {
        blocks_[nBlocks_++] = p;
    }
    return static_cast<uint8_t *>(p);
}

bool Reader::allocate()
{
    uint8_t *b = take(BOOK_BYTES), *s = take(SCRATCH_BYTES), *bu = take(BUILD_BYTES), *ix = take(INDEX_BYTES);
    frame_ = take((size_t)ROW_BYTES * H);
    strip_ = take((size_t)(W / 4) * 40);
    readCache_ = take(READ_CACHE);
    if (!b || !s || !bu || !ix || !frame_ || !strip_ || !readCache_) {
        return false;
    }
    book_.init(b, BOOK_BYTES);
    scratch_.init(s, SCRATCH_BYTES);
    build_.init(bu, BUILD_BYTES);
    index_.init(ix, INDEX_BYTES);
    const uint8_t *data[4] = {book_serif_regular, book_serif_bold, book_serif_italic, book_serif_bolditalic};
    const size_t len[4] = {book_serif_regular_len, book_serif_bold_len, book_serif_italic_len,
                           book_serif_bolditalic_len};
    const uint8_t style[4] = {StyleNone, StyleBold, StyleItalic, StyleBold | StyleItalic};
    for (int i = 0; i < 4; i++) {
        uint8_t *g = take(GLYPH_BYTES);
        if (!g) {
            return false;
        }
        glyphs_[i].init(g, GLYPH_BYTES);
        if (!faces_[i].init(data[i], (uint32_t)len[i], glyphs_[i]) || !fonts_.add(&faces_[i], style[i])) {
            return false;
        }
    }
    hyphEn_.init(k_hyph_en_us, k_hyph_en_us_size);
    hyphDe_.init(k_hyph_de_1996, k_hyph_de_1996_size);
    return true;
}

/* ---- widget pages ---------------------------------------------------------- */

void Reader::clear()
{
    for (int i = 0; i < nRoot_; i++) {
        mc_gate_ui_remove(s_app, root_[i]);
    }
    nRoot_ = 0;
    nBooks_ = nToc_ = 0;
    continue_ = library_ = sizeChoice_ = 0;
}

mc_ui_id_t Reader::add(mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(s_app, parent, kind, text, &id) != MC_OK) {
        return 0;
    }
    if (parent == MC_UI_ROOT && nRoot_ < (int)(sizeof(root_) / sizeof(root_[0]))) {
        root_[nRoot_++] = id;
    }
    return id;
}

void Reader::showLibrary(const char *msg)
{
    mc_gate_canvas_show(s_app, false);
    clear();
    screen_ = Screen::Library;
    add(MC_UI_ROOT, MC_UI_HEADING, T(BOOKS));
    if (msg) {
        add(MC_UI_ROOT, MC_UI_TEXT, msg);
    }
    mc_ui_id_t list = add(MC_UI_ROOT, MC_UI_LIST, nullptr);
    char name[MC_FS_FILE_NAME_MAX];
    uint32_t size = 0;
    mc_err_t err = MC_OK;
    static uint32_t present[128]; /* keys of all books on the card */
    int nPresent = 0;
    for (uint32_t i = 0;; i++) {
        err = mc_gate_fs_list(s_app, MC_FS_AREA_BOOKS, i, name, sizeof(name), &size);
        if (err != MC_OK) {
            break;
        }
        if (!ends_with(name, ".epub") && !ends_with(name, ".txt")) {
            continue;
        }
        uint32_t key = fnv(name, strlen(name), fnv(&size, sizeof(size)));
        if (nPresent < (int)(sizeof(present) / sizeof(present[0]))) {
            present[nPresent++] = key;
        }
        if (nBooks_ == MAX_BOOKS) {
            continue;
        }
        snprintf(names_[nBooks_], sizeof(names_[0]), "%s", name);
        Progress p;
        char pct[8], second[32], row[MC_FS_FILE_NAME_MAX + 40];
        if (load_progress(key, &p)) {
            snprintf(pct, sizeof(pct), "%u", (unsigned)p.percent);
            mc_text_fmt(second, sizeof(second), T(READ), pct);
        } else {
            mc_text_copy(second, sizeof(second), T(NEW));
        }
        /* the name without its extension */
        char shown[MC_FS_FILE_NAME_MAX];
        snprintf(shown, sizeof(shown), "%s", name);
        char *dot = strrchr(shown, '.');
        if (dot && dot != shown) {
            *dot = '\0';
        }
        snprintf(row, sizeof(row), "%s\n%s", shown, second);
        bookRows_[nBooks_] = add(list, MC_UI_LIST_ITEM, row);
        mc_gate_ui_set_icon(s_app, bookRows_[nBooks_], MC_ICON_BOOK);
        nBooks_++;
    }
    if (nBooks_ == 0) {
        add(MC_UI_ROOT, MC_UI_TEXT, err == MC_ERR_NOT_SUPPORTED ? T(NOCARD) : T(NOBOOKS));
    }
    if (err == MC_ERR_NOT_FOUND && !open_) { /* the whole folder was listed */
        purgeMissing(present, nPresent);
    }
    add(MC_UI_ROOT, MC_UI_TEXT, T(HINT));
}

void Reader::showMenu()
{
    mc_gate_canvas_show(s_app, false);
    clear();
    screen_ = Screen::Menu;
    add(MC_UI_ROOT, MC_UI_HEADING, title_);
    char pct[8], line[160];
    snprintf(pct, sizeof(pct), "%u", (unsigned)percent());
    mc_text_fmt(line, sizeof(line), T(READ), pct);
    if (isEpub_ && epub_.metadata().author[0]) {
        char both[200];
        snprintf(both, sizeof(both), "%s · %s", epub_.metadata().author, line);
        add(MC_UI_ROOT, MC_UI_TEXT, both);
    } else {
        add(MC_UI_ROOT, MC_UI_TEXT, line);
    }
    mc_ui_id_t list = add(MC_UI_ROOT, MC_UI_LIST, nullptr);
    continue_ = add(list, MC_UI_LIST_ITEM, T(CONTINUE));
    mc_gate_ui_set_icon(s_app, continue_, MC_ICON_BOOK);
    library_ = add(list, MC_UI_LIST_ITEM, T(LIBRARY));
    mc_gate_ui_set_icon(s_app, library_, MC_ICON_LIST);
    add(MC_UI_ROOT, MC_UI_TEXT, T(SIZE));
    sizeChoice_ = add(MC_UI_ROOT, MC_UI_CHOICE, T(SIZES));
    mc_gate_ui_set_value(s_app, sizeChoice_, size_);
    if (isEpub_ && epub_.tocCount()) {
        add(MC_UI_ROOT, MC_UI_DIVIDER, T(CONTENTS));
        mc_ui_id_t toc = add(MC_UI_ROOT, MC_UI_LIST, nullptr);
        for (size_t i = 0; i < epub_.tocCount() && nToc_ < MAX_TOC; i++) {
            const TocEntry *e = epub_.tocEntry(i);
            if (!e || e->depth > 1) {
                continue; /* two levels are enough on a small screen */
            }
            char t[120];
            snprintf(t, sizeof(t), "%s%s", e->depth ? "    " : "", e->title[0] ? e->title : e->href);
            tocRows_[nToc_] = add(toc, MC_UI_LIST_ITEM, t);
            tocIndex_[nToc_] = (uint16_t)i;
            nToc_++;
        }
    }
}

void Reader::showReading()
{
    clear();
    screen_ = Screen::Reading;
    mc_gate_canvas_pages(s_app, true);
    mc_gate_canvas_show(s_app, true);
    render();
}

/* ---- books ----------------------------------------------------------------- */

void Reader::closeBook()
{
    if (open_) {
        saveProgress();
    }
    open_ = false;
    hasCss_ = false;
    book_.reset();
    index_.reset();
    scratch_.reset();
}

void Reader::layoutParams()
{
    params_ = LayoutParams{};
    params_.pageWidth = W;
    params_.pageHeight = H;
    params_.marginLeft = 30;
    params_.marginRight = 30;
    params_.marginTop = 34;
    params_.marginBottom = 54;
    params_.baseSizePx = SIZES[size_];
    params_.font = &fonts_;
    params_.lineSpacingPct = 115;
    const char *lang = isEpub_ && epub_.metadata().language[0] ? epub_.metadata().language : "de";
    params_.language = lang;
    const Hyphenator *h = nullptr;
    if (lang[0] == 'e' && lang[1] == 'n') {
        h = &hyphEn_;
    } else if (lang[0] == 'd' && lang[1] == 'e') {
        h = &hyphDe_;
    }
    /* justified only where words can be hyphenated, else the gaps get wide */
    params_.hyphenator = h && h->ready() ? h : nullptr;
    params_.defaultAlign = params_.hyphenator ? TextAlign::Justify : TextAlign::Left;
    params_.stylesheet = hasCss_ ? &css_ : nullptr;
}

bool Reader::openBook(const char *name)
{
    closeBook();
    if (!source_.open(name, readCache_)) {
        return false;
    }
    snprintf(file_, sizeof(file_), "%s", name);
    uint32_t size = (uint32_t)source_.size();
    bookKey_ = fnv(name, strlen(name), fnv(&size, sizeof(size)));
    cache_.setBook(bookKey_);
    isEpub_ = ends_with(name, ".epub");
    snprintf(title_, sizeof(title_), "%s", name);
    char *dot = strrchr(title_, '.');
    if (dot && dot != title_) {
        *dot = '\0';
    }
    char msg[160];
    if (isEpub_) {
        message(T(OPENING));
        BookStatus st = epub_.open(source_, book_, scratch_);
        scratch_.reset();
        if (st != BookStatus::Ok) {
            mc_text_fmt(msg, sizeof(msg), st == BookStatus::Encrypted ? T(DRM) : T(UNREADABLE), title_,
                        status_text(st));
            showLibrary(msg);
            return false;
        }
        if (epub_.metadata().title[0]) {
            snprintf(title_, sizeof(title_), "%s", epub_.metadata().title);
        }
        spineCount_ = (uint16_t)(epub_.spineCount() < 0xFFFF ? epub_.spineCount() : 0xFFFF);
        /* the book's style sheets */
        CssStylesheetBuilder css;
        if (css.begin(book_)) {
            for (size_t i = 0; i < epub_.manifestCount(); i++) {
                const ManifestItem *m = epub_.manifestItem(i);
                const ZipEntry *e = m && m->mediaType && strcmp(m->mediaType, "text/css") == 0
                                        ? epub_.zip().find(m->href)
                                        : nullptr;
                if (e) {
                    css.addSheet(source_, *e, scratch_);
                    scratch_.reset();
                }
            }
            css_ = css.finish();
            hasCss_ = true;
        }
    } else {
        spineCount_ = 1;
    }
    if (spineCount_ == 0) {
        showLibrary(T(EMPTY));
        return false;
    }
    spineBytes_ = book_.allocArray<uint32_t>(spineCount_);
    totalBytes_ = 0;
    for (uint16_t i = 0; spineBytes_ && i < spineCount_; i++) {
        const ZipEntry *e = isEpub_ ? epub_.zip().find(epub_.spineItem(i)->href) : nullptr;
        spineBytes_[i] = isEpub_ ? (e ? e->uncompressedSize : 0) : size;
        totalBytes_ += spineBytes_[i];
    }
    open_ = true;
    mc_gate_kv_set(s_app, "last", file_, strlen(file_) + 1);
    layoutParams();
    rememberCaches();
    Progress p{};
    if (!load_progress(bookKey_, &p) || p.spine >= spineCount_) {
        p = Progress{};
    }
    if (!goTo(p.spine, p.charStart)) {
        open_ = false;
        return false;
    }
    showReading();
    return true;
}

uint32_t Reader::generation() const
{
    return layoutGenerationHash(params_, FONT_FP ^ (hasCss_ ? css_.contentHash : 0));
}

/* Removes the page caches of generation @p gen of the open book (they are
 * found by name: listing the folder would see only the first files). */
void Reader::dropCaches(uint32_t gen)
{
    char name[48];
    for (uint16_t i = 0; i < spineCount_; i++) {
        if (pageCacheName(i, gen, name, sizeof(name))) {
            cache_.remove(name);
        }
    }
}

void Reader::dropBookCaches(const CacheEntry &e)
{
    char name[48];
    cache_.setBook(e.book);
    for (uint16_t i = 0; i < e.spines; i++) {
        if (pageCacheName(i, e.gen, name, sizeof(name))) {
            cache_.remove(name);
        }
    }
    cache_.setBook(bookKey_);
}

/* Notes the caches of the open book (newest last; the oldest book's caches go
 * when the list is full). */
void Reader::rememberCaches()
{
    CacheEntry e[MAX_CACHED];
    int n = load_caches(e), k = 0;
    for (int i = 0; i < n; i++) {
        if (e[i].book != bookKey_) {
            e[k++] = e[i];
        }
    }
    if (k == MAX_CACHED) {
        dropBookCaches(e[0]);
        memmove(e, e + 1, sizeof(e[0]) * (MAX_CACHED - 1));
        k--;
    }
    e[k++] = CacheEntry{bookKey_, generation(), spineCount_, 0};
    save_caches(e, k);
}

/* Removes the caches of books no longer on the card (@p present: the keys of
 * all books there). The reading positions stay, in case a book comes back. */
void Reader::purgeMissing(const uint32_t *present, int n)
{
    CacheEntry e[MAX_CACHED];
    int m = load_caches(e), k = 0;
    for (int i = 0; i < m; i++) {
        bool there = false;
        for (int j = 0; j < n && !there; j++) {
            there = present[j] == e[i].book;
        }
        if (there) {
            e[k++] = e[i];
        } else {
            dropBookCaches(e[i]);
        }
    }
    if (k != m) {
        save_caches(e, k);
    }
}

/* Opens the page cache of a chapter, setting the chapter first if needed. */
bool Reader::openChapter(uint16_t spine)
{
    const uint32_t gen = generation();
    char name[48];
    if (!pageCacheName(spine, gen, name, sizeof(name))) {
        return false;
    }
    index_.reset();
    BookStatus st = chapter_.open(cache_, name, gen, index_);
    if (st == BookStatus::Ok && !chapter_.isPartial()) {
        spine_ = spine;
        return true;
    }
    message(T(SETTING));
    scratch_.reset();
    build_.reset();
    PageCacheWriter writer;
    if (!writer.begin(cache_, name, gen, build_)) {
        st = BookStatus::IoError;
    } else {
        uint32_t total = 0;
        if (isEpub_) {
            const ManifestItem *item = epub_.spineItem(spine);
            const ZipEntry *entry = item ? epub_.zip().find(item->href) : nullptr;
            st = entry ? ChapterLayout::layout(source_, epub_.zip(), *entry, item->href, params_, scratch_, writer,
                                               nullptr, &total)
                       : BookStatus::NotFound;
        } else {
            st = ChapterLayout::layoutPlainText(source_, params_, scratch_, writer, nullptr, &total);
        }
        if (st == BookStatus::Ok) {
            writer.setTotalChars(total);
            if (!writer.finish()) {
                st = BookStatus::IoError;
            }
        } else {
            cache_.abort(); /* no half chapter in the cache */
        }
    }
    scratch_.reset();
    build_.reset();
    if (st == BookStatus::Ok) {
        index_.reset();
        st = chapter_.open(cache_, name, gen, index_);
    }
    if (st != BookStatus::Ok) {
        char msg[160];
        mc_text_fmt(msg, sizeof(msg), T(UNREADABLE), title_, status_text(st));
        showLibrary(msg);
        return false;
    }
    spine_ = spine;
    return true;
}

/* Shows the page of @p spine that holds character @p charStart; skips
 * chapters without pages (cover images only, empty files) forward. */
bool Reader::goTo(uint16_t spine, uint32_t charStart)
{
    for (;;) {
        if (!openChapter(spine)) {
            return false;
        }
        if (chapter_.pageCount() > 0) {
            page_ = chapter_.pageForChar(charStart);
            return true;
        }
        if (spine + 1 >= spineCount_) {
            showLibrary(T(EMPTY));
            return false;
        }
        spine++;
        charStart = 0;
    }
}

void Reader::turn(int dir)
{
    const uint16_t s0 = spine_;
    const uint32_t p0 = page_;
    if (dir > 0 && page_ + 1 < chapter_.pageCount()) {
        page_++;
    } else if (dir < 0 && page_ > 0) {
        page_--;
    } else {
        /* the next (or previous) chapter that has pages */
        uint16_t s = s0;
        bool found = false;
        while (!found && (dir > 0 ? s + 1 < spineCount_ : s > 0)) {
            s = (uint16_t)(dir > 0 ? s + 1 : s - 1);
            if (!openChapter(s)) {
                return;
            }
            found = chapter_.pageCount() > 0;
        }
        if (!found) { /* start or end of the book: stay */
            if (spine_ != s0 && !openChapter(s0)) {
                return;
            }
            page_ = p0;
            render();
            return;
        }
        page_ = dir > 0 ? 0 : chapter_.pageCount() - 1;
    }
    saveProgress();
    render();
}

uint8_t Reader::percent() const
{
    if (!open_ || !totalBytes_ || !spineBytes_) {
        return 0;
    }
    uint64_t before = 0;
    for (uint16_t i = 0; i < spine_; i++) {
        before += spineBytes_[i];
    }
    uint32_t total = chapter_.totalChars();
    uint64_t within = total ? (uint64_t)spineBytes_[spine_] * chapter_.charStart(page_) / total : 0;
    if (page_ + 1 == chapter_.pageCount() && spine_ + 1 == spineCount_) {
        return 100;
    }
    return (uint8_t)((before + within) * 100 / totalBytes_);
}

void Reader::saveProgress()
{
    if (!open_ || chapter_.pageCount() == 0) {
        return;
    }
    Progress p{};
    p.spine = spine_;
    p.charStart = chapter_.charStart(page_);
    p.percent = percent();
    char key[12];
    progress_key(bookKey_, key);
    mc_gate_kv_set(s_app, key, &p, sizeof(p));
}

void Reader::tocJump(size_t i)
{
    const TocEntry *e = epub_.tocEntry(i);
    if (!e) {
        return;
    }
    for (uint16_t s = 0; s < spineCount_; s++) {
        const ManifestItem *item = epub_.spineItem(s);
        if (!item || strcmp(item->href, e->href) != 0) {
            continue;
        }
        if (!goTo(s, 0)) {
            return;
        }
        uint32_t at = 0;
        if (e->fragment && chapter_.charForAnchor(ZipCatalog::hashPath(e->fragment), &at)) {
            page_ = chapter_.pageForChar(at);
        }
        saveProgress();
        showReading();
        return;
    }
}

/* ---- drawing --------------------------------------------------------------- */

void Reader::drawLine(const char *text, int x, int baseline, uint16_t size)
{
    PageTextRun run{text, (uint16_t)strlen(text), (int16_t)x, (int16_t)baseline, size, StyleNone};
    Page page{};
    page.runs = &run;
    page.runCount = 1;
    FrameTarget frame{frame_, W, H, ROW_BYTES, FrameFormat::Mono1Dithered, FrameRotation::None};
    PageRenderer::renderText(page, fonts_, frame);
}

/* A message on a white canvas (while the book opens or a chapter is set). */
void Reader::message(const char *text)
{
    memset(frame_, 0xFF, (size_t)ROW_BYTES * H);
    drawLine(text, 30, H / 2, 20);
    mc_gate_canvas_pages(s_app, true);
    mc_gate_canvas_show(s_app, true);
    present();
}

void Reader::render()
{
    memset(frame_, 0xFF, (size_t)ROW_BYTES * H);
    size_t mark = scratch_.mark();
    Page page{};
    if (chapter_.readPage(page_, scratch_, &page) == BookStatus::Ok) {
        FrameTarget frame{frame_, W, H, ROW_BYTES, FrameFormat::Mono1Dithered, FrameRotation::None};
        if (isEpub_) {
            PageRenderer::render(page, fonts_, source_, epub_.zip(), scratch_, frame);
        } else {
            PageRenderer::renderText(page, fonts_, frame);
        }
    }
    scratch_.release(mark);
    char a[12], b[12], c[8], footer[48];
    snprintf(a, sizeof(a), "%lu", (unsigned long)(page_ + 1));
    snprintf(b, sizeof(b), "%lu", (unsigned long)chapter_.pageCount());
    snprintf(c, sizeof(c), "%u", (unsigned)percent());
    mc_text_fmt(footer, sizeof(footer), T(FOOTER), a, b, c);
    drawLine(footer, params_.marginLeft, H - 22, FOOTER_PX);
    present();
}

/* The 1-bit frame onto the canvas, in strips of 40 rows. */
void Reader::present()
{
    constexpr int STRIP = 40, OUT_ROW = W / 4;
    for (int y0 = 0; y0 < H; y0 += STRIP) {
        for (int r = 0; r < STRIP; r++) {
            const uint8_t *in = frame_ + (size_t)(y0 + r) * ROW_BYTES;
            uint8_t *out = strip_ + (size_t)r * OUT_ROW;
            for (int i = 0; i < ROW_BYTES; i++) {
                uint8_t v = in[i]; /* 8 pixels, set = white -> 2 bits 11 */
                uint8_t hi = 0, lo = 0;
                for (int k = 0; k < 4; k++) {
                    hi = (uint8_t)(hi << 2 | ((v >> (7 - k)) & 1 ? 3 : 0));
                    lo = (uint8_t)(lo << 2 | ((v >> (3 - k)) & 1 ? 3 : 0));
                }
                out[2 * i] = hi;
                out[2 * i + 1] = lo;
            }
        }
        mc_gate_canvas_draw(s_app, 0, y0, W, STRIP, strip_, (size_t)OUT_ROW * STRIP);
    }
    mc_gate_canvas_flush(s_app);
}

/* ---- main loop ------------------------------------------------------------- */

mc_err_t Reader::run()
{
    if (!allocate()) {
        add(MC_UI_ROOT, MC_UI_TEXT, T(UNREADABLE));
        return MC_ERR_NO_MEM;
    }
    size_t len = sizeof(size_);
    uint8_t size = 0;
    if (mc_gate_kv_get(s_app, "size", &size, &len) == MC_OK && len == 1 && size < 4) {
        size_ = size;
    }
    char last[MC_FS_FILE_NAME_MAX];
    len = sizeof(last);
    if (mc_gate_kv_get(s_app, "last", last, &len) != MC_OK || len == 0 || last[len - 1] != '\0' ||
        !openBook(last)) {
        if (screen_ != Screen::Library || nRoot_ == 0) {
            showLibrary();
        }
    }
    for (;;) {
        mc_ui_event_t ev;
        mc_err_t err = mc_gate_ui_next_event(s_app, &ev, MC_UI_WAIT_FOREVER);
        if (err != MC_OK) {
            closeBook();
            return err == MC_ERR_TIMEOUT ? MC_OK : err;
        }
        switch (ev.kind) {
        case MC_UI_EV_QUIT:
            closeBook();
            return MC_OK;
        case MC_UI_EV_FOREGROUND: {
            /* the card may have changed meanwhile */
            uint32_t size = 0;
            if (open_ && mc_gate_fs_size(s_app, MC_FS_AREA_BOOKS, file_, &size) != MC_OK) {
                open_ = false; /* gone: nothing to save */
                closeBook();
                showLibrary();
            } else if (screen_ == Screen::Library) {
                showLibrary();
            }
            break;
        }
        case MC_UI_EV_TAP:
            if (screen_ == Screen::Reading) {
                int x = (int)((uint32_t)ev.value >> 16), y = (int)((uint32_t)ev.value & 0xFFFF);
                if (y < MENU_EDGE) {
                    showMenu();
                } else {
                    turn(x < W / 3 ? -1 : 1);
                }
            }
            break;
        case MC_UI_EV_CHANGE:
            if (screen_ == Screen::Menu && ev.id == sizeChoice_ && ev.value >= 0 && ev.value < 4 &&
                ev.value != size_) {
                uint32_t at = chapter_.charStart(page_);
                const uint32_t old = generation();
                size_ = (uint8_t)ev.value;
                mc_gate_kv_set(s_app, "size", &size_, 1);
                layoutParams();
                dropCaches(old); /* the pages of the old size are not needed again soon */
                rememberCaches();
                if (goTo(spine_, at)) {
                    saveProgress();
                    showReading();
                }
            }
            break;
        case MC_UI_EV_CLICK:
            if (screen_ == Screen::Library) {
                for (int i = 0; i < nBooks_; i++) {
                    if (ev.id == bookRows_[i]) {
                        openBook(names_[i]);
                        break;
                    }
                }
            } else if (screen_ == Screen::Menu) {
                if (ev.id == continue_) {
                    showReading();
                } else if (ev.id == library_) {
                    closeBook();
                    mc_gate_kv_set(s_app, "last", "", 1);
                    showLibrary();
                } else {
                    for (int i = 0; i < nToc_; i++) {
                        if (ev.id == tocRows_[i]) {
                            tocJump(tocIndex_[i]);
                            break;
                        }
                    }
                }
            }
            break;
        default:
            break;
        }
    }
}

}  // namespace

extern "C" mc_err_t app_reader_main(mc_app_t *app)
{
    s_app = app;
    /* the reader object (font state, names, write buffer) lives in the app's
     * PSRAM too; its arenas are freed with the app's quota when it ends */
    void *mem = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(Reader));
    if (!mem) {
        return MC_ERR_NO_MEM;
    }
    Reader *reader = new (mem) Reader();
    mc_err_t err = reader->run();
    reader->~Reader();
    mc_gate_mem_free(app, mem);
    return err;
}
