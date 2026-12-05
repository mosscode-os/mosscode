/*
 * spore: packs, signs and lists Mosscode apps. Uses the same format code as
 * the OS (mc_spore), so a package it accepts is one the device accepts.
 *
 *   spore keygen KEY                 new key pair: KEY (secret seed, hex) and KEY.pub
 *   spore pack DIR [-o OUT]          DIR/app.json + module (+ files in DIR/assets) -> <id>-<version>.spore
 *                                    (a language or keyboard pack: app.json + assets, no module)
 *   spore sign KEY FILE              FILE.sig: Ed25519 over SHA-256(FILE), hex
 *   spore verify PUB FILE [SIG]      checks FILE.sig (exit 0 = valid)
 *   spore index --name N --key KEY --url-base URL --out DIR [--timestamp T] PKG...
 *                                    signed catalog DIR/index.json + index.json.sig
 *   spore info PKG                   shows the manifest of a package
 *   spore os KEY IMAGE VERSION [DIR] signed description of an OS update: DIR/os.json
 *                                    (version, gate ABI, file name, size, SHA-256 of
 *                                    IMAGE) + os.json.sig; IMAGE goes next to them
 *
 * Keys are never part of a repository; the catalog key of the official store
 * only lives in the signing CI.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mc_caps.h"
#include "mc_gate.h"
#include "mc_crypto.h"
#include "mc_json.h"
#include "mc_kbd.h"
#include "mc_lang_text.h"
#include "mc_spore.h"

#define MAX_FILE (4u * 1024u * 1024u)

static int die(const char *fmt, const char *arg)
{
    fprintf(stderr, "spore: ");
    fprintf(stderr, fmt, arg);
    fprintf(stderr, "\n");
    return 1;
}

static uint8_t *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    uint8_t *buf = malloc(MAX_FILE + 1);
    size_t n = buf ? fread(buf, 1, MAX_FILE + 1, f) : 0;
    fclose(f);
    if (!buf || n > MAX_FILE) {
        free(buf);
        return NULL;
    }
    *len = n;
    return buf;
}

static int write_all(const char *path, const void *data, size_t len, bool secret)
{
    int fd = open(path, O_WRONLY | O_CREAT | (secret ? O_EXCL : O_TRUNC), secret ? 0600 : 0644);
    if (fd < 0) {
        return die("cannot write %s", path);
    }
    ssize_t n = write(fd, data, len);
    close(fd);
    return n == (ssize_t)len ? 0 : die("cannot write %s", path);
}

static int load_key(const char *path, uint8_t sk[64], uint8_t pk[32])
{
    size_t len = 0;
    char *hex = (char *)read_all(path, &len);
    if (!hex) {
        return die("cannot read key %s", path);
    }
    while (len && (hex[len - 1] == '\n' || hex[len - 1] == '\r')) {
        len--;
    }
    hex[len] = '\0';
    uint8_t seed[32];
    mc_err_t err = mc_hex_decode(hex, seed, sizeof(seed));
    memset(hex, 0, len);
    free(hex);
    if (err != MC_OK) {
        return die("%s: expected 64 hex digits", path);
    }
    mc_ed25519_keypair(seed, sk, pk);
    return 0;
}

static int load_pub(const char *path, uint8_t pk[32])
{
    size_t len = 0;
    char *hex = (char *)read_all(path, &len);
    if (!hex) {
        return die("cannot read %s", path);
    }
    while (len && (hex[len - 1] == '\n' || hex[len - 1] == '\r')) {
        len--;
    }
    hex[len] = '\0';
    mc_err_t err = mc_hex_decode(hex, pk, 32);
    free(hex);
    return err == MC_OK ? 0 : die("%s: expected 64 hex digits", path);
}

static void sign_hash(const uint8_t sk[64], const void *data, size_t len, char hex[129])
{
    uint8_t hash[MC_SHA256_LEN], sig[MC_ED25519_SIG_LEN];
    mc_sha256(data, len, hash);
    mc_ed25519_sign(sig, sk, hash, sizeof(hash));
    mc_hex_encode(sig, sizeof(sig), hex);
}

/* ---- keygen ----------------------------------------------------------------- */

static int cmd_keygen(const char *path)
{
    uint8_t seed[32], sk[64], pk[32];
    if (getrandom(seed, sizeof(seed), 0) != (ssize_t)sizeof(seed)) {
        return die("no random numbers%s", "");
    }
    char hex[66]; /* 64 digits, newline, NUL */
    mc_hex_encode(seed, sizeof(seed), hex);
    mc_ed25519_keypair(seed, sk, pk);
    strcat(hex, "\n");
    if (write_all(path, hex, 65, true)) {
        return 1;
    }
    memset(hex, 0, sizeof(hex));
    memset(sk, 0, sizeof(sk));
    char pub[1024];
    snprintf(pub, sizeof(pub), "%s.pub", path);
    mc_hex_encode(pk, sizeof(pk), hex);
    printf("%s\n", hex);
    strcat(hex, "\n");
    return write_all(pub, hex, 65, false);
}

/* ---- pack ------------------------------------------------------------------- */

static mc_err_t mem_read(void *ctx, uint32_t off, void *buf, size_t len)
{
    const uint8_t **m = ctx; /* {data, end} */
    if (m[0] + off > m[1] || (size_t)(m[1] - m[0] - off) < len) {
        return MC_ERR_IO;
    }
    memcpy(buf, m[0] + off, len);
    return MC_OK;
}

static int check_manifest(const mc_spore_manifest_t *m)
{
    const char *names[MC_SPORE_MAX_CAPS];
    for (size_t i = 0; i < m->cap_count; i++) {
        names[i] = m->caps[i];
    }
    mc_caps_t caps;
    if (mc_caps_parse(names, m->cap_count, &caps, NULL) != MC_OK) {
        return die("%s: unknown capability in caps (PSRAM goes in psram_kib)", m->id);
    }
    return 0;
}

/* Checks assets/strings.txt: every line valid; sections are languages (apps)
 * or owners (language packs); in an app, a key uses the same placeholders in
 * every language. */
static int check_strings(const uint8_t *data, size_t len, bool lang_pack)
{
    if (len > (lang_pack ? 128u * 1024u : 32u * 1024u)) {
        return die("strings.txt: too large%s", "");
    }
    char *txt = malloc(len + 1);
    if (!txt) {
        return die("out of memory%s", "");
    }
    memcpy(txt, data, len);
    size_t candidates = 0, sections = 0;
    for (size_t i = 0; i < len;) {
        size_t e = i;
        while (e < len && txt[e] != '\n') {
            e++;
        }
        size_t n = e - i;
        if (n && txt[i + n - 1] == '\r') {
            n--;
        }
        if (n && txt[i] != '#') {
            candidates++;
            sections += txt[i] == '[';
        }
        i = e + 1;
    }
    size_t max = mc_lang_text_count(txt, len);
    mc_lang_text_entry_t *es = calloc(max, sizeof(*es));
    mc_lang_text_iter_t it;
    mc_lang_text_iter_init(&it, txt, len);
    size_t count = 0;
    while (es && count < max && mc_lang_text_next_inplace(&it, &es[count])) {
        count++;
    }
    int rc = 0;
    if (!es) {
        rc = die("out of memory%s", "");
    } else if (count + sections != candidates) {
        rc = die("strings.txt: %s", "a line is not a valid [section] or key=text (UTF-8, escapes \\n \\\\)");
    }
    for (size_t a = 0; !rc && a < count; a++) {
        bool ok = lang_pack ? mc_app_id_valid(es[a].section) : mc_spore_lang_valid(es[a].section);
        if (!ok) {
            rc = die("strings.txt: section [%s] is no language code (apps) or app id (language packs)",
                     es[a].section);
        }
        for (size_t b = 0; !rc && !lang_pack && b < a; b++) {
            if (strcmp(es[a].key, es[b].key) == 0 && strcmp(es[a].section, es[b].section) != 0 &&
                mc_text_placeholders(es[a].value) != mc_text_placeholders(es[b].value)) {
                rc = die("strings.txt: %s has other placeholders in another language", es[a].key);
            }
            if (strcmp(es[a].key, es[b].key) == 0 && strcmp(es[a].section, es[b].section) == 0) {
                rc = die("strings.txt: %s twice in one section", es[a].key);
            }
        }
    }
    free(es);
    free(txt);
    return rc;
}

static int cmd_pack(const char *dir, const char *out)
{
    char path[1024];
    size_t jlen = 0, wlen = 0;
    snprintf(path, sizeof(path), "%s/app.json", dir);
    uint8_t *json = read_all(path, &jlen);
    if (!json) {
        return die("cannot read %s", path);
    }
    mc_spore_manifest_t m;
    if (mc_spore_manifest_parse((const char *)json, jlen, NULL, &m) != MC_OK || check_manifest(&m)) {
        return die("%s: invalid manifest", path);
    }
    bool lang_pack = m.type == MC_SPORE_TYPE_LANG, kbd_pack = m.type == MC_SPORE_TYPE_KEYBOARD;
    bool has_layout = false;
    uint8_t *wasm = NULL;
    if (!lang_pack && !kbd_pack) {
        snprintf(path, sizeof(path), "%s/%s", dir, m.entry);
        wasm = read_all(path, &wlen);
        if (!wasm || wlen < 8 || memcmp(wasm, "\0asm", 4) != 0) {
            free(json);
            free(wasm);
            return die("%s: missing or not a WebAssembly module", path);
        }
    }

    mc_spore_file_t files[MC_SPORE_MAX_ENTRIES];
    static char names[MC_SPORE_MAX_ENTRIES][MC_SPORE_NAME_MAX];
    size_t n = 0;
    bool has_strings = false;
    files[n++] = (mc_spore_file_t){"app.json", json, jlen};
    if (wasm) {
        files[n++] = (mc_spore_file_t){m.entry, wasm, wlen};
    }
    size_t total = jlen + wlen;
    snprintf(path, sizeof(path), "%s/assets", dir);
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        if (n == MC_SPORE_MAX_ENTRIES) {
            return die("more than %s entries", "16");
        }
        char ap[2048];
        if (snprintf(names[n], MC_SPORE_NAME_MAX, "assets/%s", e->d_name) >= MC_SPORE_NAME_MAX ||
            snprintf(ap, sizeof(ap), "%s/%s", path, e->d_name) >= (int)sizeof(ap)) {
            return die("asset name too long: %s", e->d_name);
        }
        size_t alen = 0;
        uint8_t *a = read_all(ap, &alen);
        if (!a) {
            return die("cannot read %s", ap);
        }
        if (strcmp(e->d_name, "strings.txt") == 0) {
            has_strings = true;
            if (check_strings(a, alen, lang_pack)) {
                return 1;
            }
        }
        if (strcmp(e->d_name, "layout.txt") == 0) {
            static mc_kbd_layout_t layout;
            char why[96];
            has_layout = true;
            if (mc_kbd_parse((const char *)a, alen, &layout, why, sizeof(why)) != MC_OK) {
                return die("layout.txt: %s", why);
            }
        }
        files[n] = (mc_spore_file_t){names[n], a, alen};
        n++;
        total += alen;
    }
    if (d) {
        closedir(d);
    }
    if (lang_pack && !has_strings) {
        return die("%s: a language pack needs assets/strings.txt", dir);
    }
    if (kbd_pack && !has_layout) {
        return die("%s: a keyboard pack needs assets/layout.txt", dir);
    }
    size_t cap = total + 4096;
    uint8_t *pkg = malloc(cap);
    size_t len = 0;
    if (!pkg || mc_spore_build(files, n, pkg, cap, &len) != MC_OK) {
        return die("cannot build the package (bad asset name?)%s", "");
    }
    /* Read it back like the device does. */
    const uint8_t *mem[2] = {pkg, pkg + len};
    mc_spore_dir_t dir_check;
    if (mc_spore_open(mem_read, mem, (uint32_t)len, &dir_check) != MC_OK) {
        return die("package does not read back%s", "");
    }
    char def[MC_APP_ID_MAX + MC_SPORE_VERSION_MAX + 8];
    if (!out) {
        snprintf(def, sizeof(def), "%s-%s.spore", m.id, m.version);
        out = def;
    }
    int rc = write_all(out, pkg, len, false);
    if (!rc) {
        printf("%s (%zu bytes)\n", out, len);
    }
    for (size_t i = 0; i < n; i++) {
        free((void *)files[i].data);
    }
    free(pkg);
    return rc;
}

/* ---- sign / verify ---------------------------------------------------------- */

static int cmd_sign(const char *key, const char *file)
{
    uint8_t sk[64], pk[32];
    if (load_key(key, sk, pk)) {
        return 1;
    }
    size_t len = 0;
    uint8_t *data = read_all(file, &len);
    if (!data) {
        return die("cannot read %s", file);
    }
    char hex[130];
    sign_hash(sk, data, len, hex);
    free(data);
    memset(sk, 0, sizeof(sk));
    strcat(hex, "\n");
    char path[1024];
    snprintf(path, sizeof(path), "%s.sig", file);
    return write_all(path, hex, 129, false);
}

static int cmd_verify(const char *pub, const char *file, const char *sig_path)
{
    uint8_t pk[32];
    if (load_pub(pub, pk)) {
        return 1;
    }
    char path[1024];
    if (!sig_path) {
        snprintf(path, sizeof(path), "%s.sig", file);
        sig_path = path;
    }
    size_t len = 0, slen = 0;
    uint8_t *data = read_all(file, &len);
    char *hex = (char *)read_all(sig_path, &slen);
    if (!data || !hex) {
        return die("cannot read %s or its signature", file);
    }
    while (slen && (hex[slen - 1] == '\n' || hex[slen - 1] == '\r')) {
        slen--;
    }
    hex[slen] = '\0';
    uint8_t sig[64], hash[32];
    mc_sha256(data, len, hash);
    free(data);
    bool ok = mc_hex_decode(hex, sig, sizeof(sig)) == MC_OK && mc_ed25519_verify(sig, pk, hash, sizeof(hash));
    free(hex);
    if (!ok) {
        printf("INVALID %s\n", file);
        return 1;
    }
    printf("ok %s\n", file);
    return 0;
}

/* ---- index -------------------------------------------------------------------- */

static void json_str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            fprintf(f, "\\%c", c);
        } else if (c < 0x20) {
            fprintf(f, "\\u%04x", c);
        } else {
            fputc(c, f);
        }
    }
    fputc('"', f);
}

static int read_pkg_manifest(const uint8_t *pkg, size_t len, mc_spore_manifest_t *m)
{
    const uint8_t *mem[2] = {pkg, pkg + len};
    mc_spore_dir_t dir;
    if (mc_spore_open(mem_read, mem, (uint32_t)len, &dir) != MC_OK) {
        return 1;
    }
    const mc_spore_entry_t *e = mc_spore_find(&dir, "app.json");
    static char json[MC_SPORE_MANIFEST_MAX];
    if (!e || mc_spore_read_entry(mem_read, mem, e, json, sizeof(json)) != MC_OK ||
        mc_spore_manifest_parse(json, e->size, NULL, m) != MC_OK || check_manifest(m)) {
        return 1;
    }
    if (m->type == MC_SPORE_TYPE_LANG) {
        return !mc_spore_find(&dir, "assets/strings.txt");
    }
    if (m->type == MC_SPORE_TYPE_KEYBOARD) {
        return !mc_spore_find(&dir, "assets/layout.txt");
    }
    const mc_spore_entry_t *w = mc_spore_find(&dir, m->entry);
    return !w || w->size < 8;
}

/* Copies the "i18n" object of the package's app.json as it is (it was
 * checked when the manifest was parsed). */
static void write_i18n(FILE *f, const uint8_t *pkg, size_t len)
{
    const uint8_t *mem[2] = {pkg, pkg + len};
    mc_spore_dir_t dir;
    static char json[MC_SPORE_MANIFEST_MAX];
    static mc_json_tok_t toks[512];
    const mc_spore_entry_t *e = NULL;
    mc_json_t doc;
    if (mc_spore_open(mem_read, mem, (uint32_t)len, &dir) != MC_OK || !(e = mc_spore_find(&dir, "app.json")) ||
        mc_spore_read_entry(mem_read, mem, e, json, sizeof(json)) != MC_OK ||
        mc_json_parse(&doc, json, e->size, toks, sizeof(toks) / sizeof(toks[0])) != MC_OK) {
        return;
    }
    int i18n = mc_json_get(&doc, 0, "i18n");
    if (mc_json_type(&doc, i18n) == MC_JSON_OBJECT) {
        fprintf(f, ",\n     \"i18n\": %.*s", (int)(doc.toks[i18n].end - doc.toks[i18n].start),
                json + doc.toks[i18n].start);
    }
}

static int cmd_index(int argc, char **argv)
{
    const char *name = NULL, *key = NULL, *url_base = NULL, *out = NULL;
    long long ts = (long long)time(NULL);
    int i = 0;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            name = argv[++i];
        } else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
            key = argv[++i];
        } else if (strcmp(argv[i], "--url-base") == 0 && i + 1 < argc) {
            url_base = argv[++i];
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out = argv[++i];
        } else if (strcmp(argv[i], "--timestamp") == 0 && i + 1 < argc) {
            ts = atoll(argv[++i]);
        } else {
            break;
        }
    }
    if (!name || !key || !url_base || !out || i == argc) {
        return die("usage: spore index --name N --key KEY --url-base URL --out DIR [--timestamp T] PKG...%s", "");
    }
    uint8_t sk[64], pk[32];
    if (load_key(key, sk, pk)) {
        return 1;
    }
    char path[1024];
    snprintf(path, sizeof(path), "%s/index.json", out);
    FILE *f = fopen(path, "w");
    if (!f) {
        return die("cannot write %s", path);
    }
    fprintf(f, "{\n  \"catalog\": ");
    json_str(f, name);
    fprintf(f, ",\n  \"timestamp\": %lld,\n  \"apps\": [", ts);
    for (int k = i; k < argc; k++) {
        size_t len = 0;
        uint8_t *pkg = read_all(argv[k], &len);
        mc_spore_manifest_t m;
        if (!pkg || read_pkg_manifest(pkg, len, &m)) {
            fclose(f);
            return die("%s: not a valid package", argv[k]);
        }
        uint8_t hash[32];
        char hhex[65], shex[130];
        mc_sha256(pkg, len, hash);
        mc_hex_encode(hash, 32, hhex);
        sign_hash(sk, pkg, len, shex);
        const char *base = strrchr(argv[k], '/');
        base = base ? base + 1 : argv[k];
        char url[MC_SPORE_URL_MAX];
        if (snprintf(url, sizeof(url), "%s/%s", url_base, base) >= (int)sizeof(url)) {
            fclose(f);
            return die("URL too long for %s", base);
        }
        fprintf(f, "%s\n    {\"id\": ", k > i ? "," : "");
        json_str(f, m.id);
        if (m.type == MC_SPORE_TYPE_LANG) {
            fprintf(f, ", \"type\": \"lang\", \"lang\": \"%s\"", m.lang);
        } else if (m.type == MC_SPORE_TYPE_KEYBOARD) {
            fprintf(f, ", \"type\": \"keyboard\", \"layout\": \"%s\"", m.layout);
        }
        fprintf(f, ", \"name\": ");
        json_str(f, m.name);
        fprintf(f, ", \"version\": \"%s\", \"os_min\": \"%s\",\n     \"caps\": [", m.version, m.os_min);
        for (size_t c = 0; c < m.cap_count; c++) {
            fprintf(f, "%s\"%s\"", c ? ", " : "", m.caps[c]);
        }
        fprintf(f, "], \"size_kib\": %zu, \"category\": ", (len + 1023) / 1024);
        json_str(f, m.category);
        fprintf(f, ",\n     \"description\": ");
        json_str(f, m.description);
        write_i18n(f, pkg, len);
        fprintf(f, ",\n     \"url\": ");
        json_str(f, url);
        fprintf(f, ",\n     \"sha256\": \"%s\",\n     \"sig\": \"%s\"}", hhex, shex);
        free(pkg);
    }
    fprintf(f, "\n  ]\n}\n");
    if (fclose(f) != 0) {
        return die("cannot write %s", path);
    }
    int rc = cmd_sign(key, path);
    memset(sk, 0, sizeof(sk));
    if (!rc) {
        printf("%s (%d apps), signed with %s.pub\n", path, argc - i, key);
    }
    return rc;
}

static int cmd_info(const char *file)
{
    size_t len = 0;
    uint8_t *pkg = read_all(file, &len);
    mc_spore_manifest_t m;
    if (!pkg || read_pkg_manifest(pkg, len, &m)) {
        return die("%s: not a valid package", file);
    }
    uint8_t hash[32];
    char hex[65];
    mc_sha256(pkg, len, hash);
    free(pkg);
    mc_hex_encode(hash, 32, hex);
    printf("id:       %s\nname:     %s\nversion:  %s\nos_min:   %s\nentry:    %s\npsram:    %u KiB\ncaps:    ", m.id,
           m.name, m.version, m.os_min, m.entry, (unsigned)m.psram_kib);
    for (size_t c = 0; c < m.cap_count; c++) {
        printf(" %s", m.caps[c]);
    }
    if (m.type == MC_SPORE_TYPE_LANG) {
        printf("\ntype:     language pack %s (%s)%s%s", m.lang, m.lang_name, m.layout[0] ? ", keyboard " : "",
               m.layout);
    } else if (m.type == MC_SPORE_TYPE_KEYBOARD) {
        printf("\ntype:     keyboard layout %s (%s)", m.layout, m.layout_name);
    }
    printf("\nsize:     %zu bytes\nsha256:   %s\n", len, hex);
    return 0;
}

static int cmd_os(const char *key, const char *image, const char *version, const char *dir)
{
    uint8_t sk[64], pk[32];
    if (!mc_spore_version_valid(version)) {
        return die("%s: not a version (MAJOR.MINOR.PATCH)", version);
    }
    if (load_key(key, sk, pk)) {
        return 1;
    }
    size_t len = 0;
    uint8_t *data = read_all(image, &len);
    if (!data) {
        memset(sk, 0, sizeof(sk));
        return die("cannot read %s", image);
    }
    /* the ESP-IDF image starts with the magic byte 0xE9 */
    if (len < 256 || data[0] != 0xE9) {
        free(data);
        memset(sk, 0, sizeof(sk));
        return die("%s: not an ESP32 app image", image);
    }
    uint8_t h[32];
    mc_sha256(data, len, h);
    free(data);
    char hex[65];
    mc_hex_encode(h, sizeof(h), hex);
    const char *file = strrchr(image, '/');
    file = file ? file + 1 : image;
    char json[512], path[1024];
    int n = snprintf(json, sizeof(json),
                     "{\"version\": \"%s\", \"abi\": \"%d.%d\", \"file\": \"%s\", \"size\": %zu, \"sha256\": \"%s\"}\n",
                     version, MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR, file, len, hex);
    snprintf(path, sizeof(path), "%s/os.json", dir ? dir : ".");
    if (n <= 0 || (size_t)n >= sizeof(json) || write_all(path, json, (size_t)n, false)) {
        memset(sk, 0, sizeof(sk));
        return die("cannot write %s", path);
    }
    char sig[130];
    sign_hash(sk, json, (size_t)n, sig);
    memset(sk, 0, sizeof(sk));
    strcat(sig, "\n");
    snprintf(path, sizeof(path), "%s/os.json.sig", dir ? dir : ".");
    if (write_all(path, sig, 129, false)) {
        return 1;
    }
    printf("%s/os.json: Mosscode %s, %zu bytes; put %s next to it\n", dir ? dir : ".", version, len, file);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "keygen") == 0) {
        return cmd_keygen(argv[2]);
    }
    if (argc >= 3 && strcmp(argv[1], "pack") == 0) {
        const char *out = argc >= 5 && strcmp(argv[3], "-o") == 0 ? argv[4] : NULL;
        return cmd_pack(argv[2], out);
    }
    if (argc == 4 && strcmp(argv[1], "sign") == 0) {
        return cmd_sign(argv[2], argv[3]);
    }
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "verify") == 0) {
        return cmd_verify(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
    }
    if (argc >= 2 && strcmp(argv[1], "index") == 0) {
        return cmd_index(argc - 2, argv + 2);
    }
    if (argc == 3 && strcmp(argv[1], "info") == 0) {
        return cmd_info(argv[2]);
    }
    if ((argc == 5 || argc == 6) && strcmp(argv[1], "os") == 0) {
        return cmd_os(argv[2], argv[3], argv[4], argc == 6 ? argv[5] : NULL);
    }
    fprintf(stderr,
            "usage: spore keygen KEY | pack DIR [-o OUT] | sign KEY FILE | verify PUB FILE [SIG] |\n"
            "       index --name N --key KEY --url-base URL --out DIR [--timestamp T] PKG... | info PKG |\n"
            "       os KEY IMAGE VERSION [DIR]\n");
    return 2;
}
