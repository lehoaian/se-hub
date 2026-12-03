// PC tests for catalog parsing, version compare and NRO version reading.
// Build/run: sh test/run_tests.sh   (from nx/se-hub)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/catalog.h"
#include "../source/third_party/monocypher-ed25519.h"
#include "../source/update_key.h"

static int pass, fail;
#define CHECK(c, ...) do { if (c) pass++; else { fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc(l + 1);
    *n = fread(b, 1, l, f);
    b[*n] = 0;
    fclose(f);
    return b;
}

static void test_versions(void) {
    CHECK(ver_cmp("1.0.0", "1.0.0") == 0, "eq");
    CHECK(ver_cmp("1.0.10", "1.0.9") > 0, "numeric not lexical");
    CHECK(ver_cmp("0.6.17", "0.6.2") > 0, "0.6.17 > 0.6.2");
    CHECK(ver_cmp("v1.2.0", "1.2") == 0, "leading v / missing part");
    CHECK(ver_cmp("1.1.0", "1.0.99") > 0, "minor wins");
    CHECK(ver_cmp("", "0.0.1") < 0, "empty is 0");
    CHECK(ver_cmp("2.0.0", "10.0.0") < 0, "2 < 10");
    CHECK(ver_cmp("1.0.0-beta", "1.0.0") == 0, "suffix ignored");
    CHECK(ver_valid("0.5.5") && ver_valid("v1") && !ver_valid("") && !ver_valid("abc"), "valid");
}

static void test_paths(void) {
    CHECK(cat_path_ok("sdmc:/switch/botw-se.nro"), "path ok");
    CHECK(cat_path_ok("sdmc:/switch/se/botw-se.nro"), "subdir ok");
    CHECK(!cat_path_ok("sdmc:/switch/../atmosphere/x.nro"), "dotdot");
    CHECK(!cat_path_ok("sdmc:/atmosphere/package3"), "outside switch");
    CHECK(!cat_path_ok("sdmc:/switch/botw-se.txt"), "not nro");
    CHECK(!cat_path_ok("sdmc:/switch/.nro"), "empty name");
    CHECK(!cat_path_ok("sdmc:/switch/a b.nro"), "space");
    CHECK(cat_rel_ok("img/botw/icon.jpg") && !cat_rel_ok("../x.jpg") && !cat_rel_ok("/img/x.jpg") && !cat_rel_ok("img/x.exe"), "rel");
}

static void test_inline(void) {
    const char *js =
        "{\"v\":1,\"base\":\"https://example.com/c/\",\"hub\":{\"version\":\"1.1.0\",\"nro\":\"https://e/x.nro\",\"sig\":\"https://e/x.nro.sig\",\"size\":42},"
        "\"apps\":[{\"id\":\"a\",\"name\":\"A SE\",\"status\":\"beta\",\"desc\":{\"vi\":\"S\\u1eeda ti\\u1ec1n \\ud83d\\ude00\",\"en\":\"\"},"
        "\"version\":\"1.2.3\",\"size\":2345678,\"nro\":\"https://e/a.nro\",\"sig\":\"https://e/a.nro.sig\",\"path\":\"sdmc:/switch/a-se.nro\","
        "\"titles\":[\"01007EF00011E000\",\"bad\"],\"icon\":\"img/a/icon.jpg\",\"shots\":{\"vi\":[\"img/a/1_vi.jpg\",\"../evil.jpg\"],\"en\":[]},\"extra\":[1,{\"x\":null},true]},"
        "{\"id\":\"b\",\"name\":\"B\",\"status\":\"soon\",\"path\":\"sdmc:/../../x.nro\",\"version\":\"\",\"nro\":\"\",\"sig\":\"\"},"
        "{\"name\":\"no id\"}]}";
    Catalog *c = malloc(sizeof *c);
    CHECK(cat_parse(js, strlen(js), c), "inline parse");
    CHECK(c->napps == 2, "napps %d", c->napps);
    CHECK(!strcmp(c->hub_version, "1.1.0") && c->hub_size == 42, "hub");
    CatApp *a = &c->apps[0];
    CHECK(a->status == ST_BETA, "status");
    CHECK(!strcmp(a->desc[0], "S\xe1\xbb\xad" "a ti\xe1\xbb\x81n \xf0\x9f\x98\x80"), "unicode escapes: %s", a->desc[0]);
    CHECK(!strcmp(a->desc[1], a->desc[0]), "en falls back to vi");
    CHECK(a->size == 2345678, "size");
    CHECK(a->ntitles == 1 && a->titles[0] == 0x01007EF00011E000ULL, "titles");
    CHECK(a->nshots[0] == 1 && a->nshots[1] == 0, "shots filtered");
    const char (*l)[128];
    CHECK(cat_shots(a, 1, &l) == 1 && !strcmp(l[0], "img/a/1_vi.jpg"), "en shots fall back to vi");
    CHECK(cat_downloadable(a), "downloadable");
    CHECK(c->apps[1].status == ST_SOON && !c->apps[1].path[0] && !cat_downloadable(&c->apps[1]), "soon + bad path cleared");
    const char *bad[] = {"", "[]", "{", "{\"v\":1,\"apps\":[}", "{\"v\":1,\"apps\":[]} x", "{\"v\":0,\"apps\":[]}", "{\"v\":1}", "{\"v\":1,\"apps\":[\"\\x\"]}"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!cat_parse(bad[i], strlen(bad[i]), c), "bad json %u rejected", i);
    // fuzz-ish: every truncation of a valid doc must be rejected without crashing
    int ok = 1;
    for (size_t k = 0; k < strlen(js); k++) if (cat_parse(js, k, c)) ok = 0;
    CHECK(ok, "truncations rejected");
    free(c);
}

static void test_file(const char *path, int expect_apps, int expect_rel) {
    size_t n;
    char *b = slurp(path, &n);
    CHECK(b != NULL, "read %s", path);
    if (!b) return;
    Catalog *c = malloc(sizeof *c);
    CHECK(cat_parse(b, n, c), "parse %s", path);
    CHECK(c->napps == expect_apps, "%s napps %d", path, c->napps);
    int rel = 0;
    for (int i = 0; i < c->napps; i++) {
        CatApp *a = &c->apps[i];
        if (cat_downloadable(a)) rel++;
        CHECK(a->icon[0], "%s %s icon", path, a->id);
        CHECK(a->path[0], "%s %s path", path, a->id);
        printf("  %-6s %-8s st=%d v=%-7s size=%-9lld titles=%d shots vi=%d en=%d\n", a->id, a->name, a->status, a->version, a->size, a->ntitles,
               a->nshots[0], a->nshots[1]);
    }
    CHECK(rel == expect_rel, "%s downloadable %d", path, rel);
    free(c);
    free(b);
}

static void test_nro(const char *path, const char *prefix) {
    char v[32];
    bool ok = nro_read_version(path, v, sizeof v);
    CHECK(ok && !strncmp(v, prefix, strlen(prefix)), "%s version '%s' (want %s*)", path, v, prefix);
    printf("  %s -> %s\n", path, v);
    size_t n;
    unsigned char *b = (unsigned char *)slurp(path, &n);
    char v2[32];
    CHECK(b && nro_version_mem(b, n, v2, sizeof v2) && !strcmp(v, v2), "mem reader agrees");
    // truncated / corrupted copies must fail cleanly
    if (b) {
        CHECK(!nro_version_mem(b, 0x100, v2, sizeof v2), "truncated nro");
        b[0x10] = 'X';
        CHECK(!nro_version_mem(b, n, v2, sizeof v2), "bad magic");
    }
    free(b);
}

// the signature check used before writing any .nro (same call as net_sig_ok in source/net.c)
static void test_sig(const char *nro, const char *sigf) {
    size_t n, sn;
    unsigned char *b = (unsigned char *)slurp(nro, &n), *sg = (unsigned char *)slurp(sigf, &sn);
    CHECK(b && sg && sn == 64, "read %s + sig", nro);
    if (b && sg && sn == 64) {
        CHECK(crypto_ed25519_check(sg, UPDATE_PUBKEY, b, n) == 0, "%s signature valid", nro);
        b[n / 2] ^= 1;
        CHECK(crypto_ed25519_check(sg, UPDATE_PUBKEY, b, n) != 0, "%s tampered byte rejected", nro);
        b[n / 2] ^= 1;
        sg[5] ^= 0x80;
        CHECK(crypto_ed25519_check(sg, UPDATE_PUBKEY, b, n) != 0, "%s tampered signature rejected", nro);
    }
    free(b);
    free(sg);
}

int main(void) {
    test_versions();
    test_paths();
    test_inline();
    test_file("test/apps.json", 9, 4);
    test_file("catalog/apps.json", 8, 3);
    test_nro("../botw-se/botw-se.nro", "0.6.");
    test_nro("../d2r-se/d2r-se.nro", "0.5.");
    test_nro("se-hub.nro", "1.0.0");
    test_sig("../botw-se/botw-se.nro", "../botw-se/botw-se.nro.sig");
    test_sig("../totk-se/totk-se.nro", "../totk-se/totk-se.nro.sig");
    { /* a .nro rebuilt after signing must be refused */ size_t n, sn; unsigned char *b = (unsigned char *)slurp("../d2r-se/d2r-se.nro", &n), *sg = (unsigned char *)slurp("../d2r-se/d2r-se.nro.sig", &sn);
      if (b && sg && sn == 64) { CHECK(crypto_ed25519_check(sg, UPDATE_PUBKEY, b, n) != 0, "stale d2r sig rejected"); }
      free(b); free(sg); }
    char v[32];
    CHECK(!nro_read_version("test/does-not-exist.nro", v, sizeof v), "missing file -> not installed");
    CHECK(!nro_read_version("test/apps.json", v, sizeof v), "non-nro file");
    printf("%d/%d passed\n", pass, pass + fail);
    return fail ? 1 : 0;
}
