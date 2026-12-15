#include "resource_digest.h"
#include "test.h"
#include "tiff.h"
#include "tiff_fixtures.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The TIFF profile (tiff.h): each fixture made by ImageMagick from samples
 * tests/tiff/make_fixtures.py chose (Pillow reading the 8-bit ones back to them), decoded to those
 * samples and to straight RGBA by digest, in every layout, compression, depth and byte order the
 * profile reads; then every cut short of what the header reads, files ImageMagick writes in forms
 * the profile refuses, hand-made refusals, damaged data, the memory bound, every allocation
 * failure and seeded corruptions, none of which may read out of bounds (sanitizer builds). */

typedef struct expected
{
    const char *name;
    unsigned colours;
    bool alpha;
    unsigned depth;
    const char *file, *samples, *rgba; /* SHA-256 of the bytes, the shown samples and the RGBA. */
} expected;

static const expected fixtures[] = {
    {"grey8-none.tif", 1, false, 8,
     "a8dbffd4f15b4731cb2ad5caa3ce174c81902276ac89c78dfff08878b0d869c4",
     "40130dce6c0274f0163c030f915366a8b85b5ebe59a295ca378403e0fe600cd0",
     "9d272cd394ea624c9e7a406f023255ee8ae7b0ccca00deaace5e87c0c8ead578"},
    {"grey8-white-packbits.tif", 1, false, 8,
     "53dcaad64c6c733ac5af8ee9668edc076fd243e3258eca8298c89270098a973c",
     "46370b2d56a424b9ea46305bb04d709f5324df87bb94224333b9f6c9f461d7ac",
     "fb0f1c5a9c4721830e92ee90e4cdc368cc7acaaafa66e291c21f35d602ba9cb0"},
    {"grey16-lzw-predictor.tif", 1, false, 16,
     "7fbec7d9325ea4cd09662976b19c7b2f6af0dfd73725cb58a1a0df47ec394fba",
     "60491c7f60d16609698ba59e0901ccd002377569988ca544fbe5a555da48b38b",
     "76e79e370c09f96b74999d2e034455f1c669685f94b02cac45f9c67bdfdc4b9b"},
    {"rgb8-lzw.tif", 3, false, 8,
     "73b9bcd2b19db9e8b7eed7e3b437b80cb1e2fa8293bd416906126ab8cb867504",
     "6d475e87f2a7986a177c00f5333bd544bb4cf34bc3c32081ef34e1802078bae8",
     "19b93cf71be77b65a7e0c136040386dc9c016dd46254f62ecfe8517ebdd49e21"},
    {"rgb8-lzw-predictor-tiles.tif", 3, false, 8,
     "1b546d3461a1e8b82ff3ff0d15df5b8c845c8048935a24f2e8a751c592054dcc",
     "2752123cd700875b3a30b6558f5a128eb5b5132b8d936f1304e52b5ec4117b06",
     "e0d64c6dcd1825d28507bf1c35d49ca1caf9998ca7fc850d43eabe3b58e3c096"},
    {"rgb16-deflate-predictor.tif", 3, false, 16,
     "f5b88c04b40594b08f9a4be5491a7a4af283bfbd048f22dc591ef048b16cf1f2",
     "10d8556223c6a2d02a334aef5eccdfbb96ad0a3e08fadb207e13a3f10dff8b7b",
     "3dc29fa46e75533e6f6fa90cf6e22451aa31afa683e5cef5dd675cc720224ac4"},
    {"rgb16-deflate-planar.tif", 3, false, 16,
     "5efb3ae86e0a8573a7ce1f3b699895c167db984566673c2254ecc66702af780a",
     "e0de6e689b931427fb1d4ef8ba07f9a6e8d13fb159a97671c2743686e622c3d9",
     "bf739e2fc77b9a72bafc0c2d6ab2a4828bd2156caabd79150c0d208eb7bed408"},
    {"rgba8-deflate.tif", 3, true, 8,
     "b33423ba943deecf863a7a5e21ccd783a11fd5505bfc43c6867830c60e9294da",
     "9ce9ed321eba949e65a80b9cb22e2a0a61dada9d0b801b283b6f33e36e6cb8d2",
     "9ce9ed321eba949e65a80b9cb22e2a0a61dada9d0b801b283b6f33e36e6cb8d2"},
    {"rgba16-packbits-tiles.tif", 3, true, 16,
     "43863713317ca90857f8fc40a3ac82996a0219fc2eebe2cd6787714fdb7e9141",
     "8ee1d2684d2c5c0707fb6edbeca13be20eea5da43af045a03d6c287c3879df98",
     "7e33d0d088c9510c25bcfe089e26481b9f068e483b31b289b2cedc5a80898a9d"},
    {"cmyk8-lzw.tif", 4, false, 8,
     "1c4e0b99b5e21c111b91ef4223039c920298e0b0f3b18530508a69a28bab7966",
     "46928bd42934419e7fd11bc250263a5efd373a3ac5a826ba3d5ba7c801b7dba9",
     "afdaded211a6a146421ec5a24bca08628357e66476590d3d5e806fc0064e474b"},
    {"cmyk16-none.tif", 4, false, 16,
     "a6c2a65ae1b924b112fd1ddee9d7b8211f0217648a4e992ea6672fe7b53c6bcc",
     "616e1fc9cc6421b06045cd9fe2720f0aaa03dd71f8cef7a65ec0792feca2f8ce",
     "66ffb7f87c1949e6595a9fbe9d23c8e4bfe0acda19cfc0a9d2adc26802864804"},
    {"rgba8-lzw-planar-tiles.tif", 3, true, 8,
     "a07d30790b4538965fde403a84b9eb4fbb9cce3762b4744c4680a1edc690a3e3",
     "a8a2ade3e4ae5ee1eaadbde4f356ae13c65863922b23bee261938c00e2fb5959",
     "a8a2ade3e4ae5ee1eaadbde4f356ae13c65863922b23bee261938c00e2fb5959"},
    {"grey8-two-pages.tif", 1, false, 8,
     "421bf344b01a5a217a3f8143a6387b20848df2c239367608b53219e019bef4e5",
     "4bfb404ab80e1672902a5e3768f8f53924b26ff9a9fed734de3f784fa9129d70",
     "a6a6d063e9bc0d6ccf8601670b07adfdbc606d0ed9ce55787bb18e484874f159"},
    {"rgb8-oriented.tif", 3, false, 8,
     "a5d7f9db10fed0660172bc7c513677b7b5b86313e7a6e30f73a967f268cc7167",
     "8ffa5f8c2234267bf309a2265a086824b0d5180dff3523089be0628f27c73d96",
     "5252bfde13d4226e1a559ba7e83d6b30308e76077bbfbc1892dae6365f77aefa"},
    {"rgba8-associated.tif", 3, true, 8,
     "23f91f803621d879a1b3811c818b9994b10ec10181d1f76857b959584fdb9fc4",
     "5839a0b1a428779d9d5eeae7b8721c3ad89e0cf084d0444d97ed67171ef5de44",
     "5839a0b1a428779d9d5eeae7b8721c3ad89e0cf084d0444d97ed67171ef5de44"},
    {"rgba8-associated-msb.tif", 3, true, 8,
     "2c0b79baa83be00a9b4f81edbb2ab15e32284c440824304483d2f764dab904b2",
     "5839a0b1a428779d9d5eeae7b8721c3ad89e0cf084d0444d97ed67171ef5de44",
     "5839a0b1a428779d9d5eeae7b8721c3ad89e0cf084d0444d97ed67171ef5de44"},
    {"cmyk8-profile.tif", 4, false, 8,
     "a5ceb62a9da82348e1dabe3b1dc1be5b9eb3715cd5b8b0004cb9fbfc401aa009",
     "010759a1aaa1bce3cb16b82e05531ce17d0eb463827add4520462a99e735e415",
     "e6c6c4766abf452f603618a13e865e2dda81d10e97d4b46f37085d35d2630273"},
    {"rgb8-profile.tif", 3, false, 8,
     "08a47662b356e3845170ae0f544d0ab718969a6844ce810922e757f32fd55a8b",
     "7f9ccc5a8b4f394806c7627510b77e0ee7f76a5056ad1e312822688722bf017c",
     "81f17f171d199943f5cd49ac460d4412542d13db68f8ee753cb457928b8fb6d2"},
};

static const tiff_fixture *fixture(const char *name)
{
    for (size_t i = 0; i < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++i)
    {
        if (!strcmp(tiff_fixtures[i].name, name))
        {
            return &tiff_fixtures[i];
        }
    }
    CHECK(false); /* Every fixture named is embedded. */
    return NULL;
}

static void hex_of(const unsigned char digest[32], char text[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i)
    {
        text[2 * i] = digits[digest[i] >> 4];
        text[2 * i + 1] = digits[digest[i] & 15];
    }
    text[64] = 0;
}

static bool hex_digest(const unsigned char *bytes, size_t count, const char *hex)
{
    unsigned char digest[32];
    CHECK(litryn_resource_digest(bytes, count, digest) == LITRYN_OK);
    char text[65];
    hex_of(digest, text);
    return !strcmp(text, hex);
}

/* A decode's rows gathered whole, and as RGBA. */
typedef struct gathered
{
    const litryn_tiff_header *h;
    unsigned char samples[200000], rgba[100000];
    uint32_t next;
    size_t size;
} gathered;

static litryn_result gather(void *user, uint32_t y, const unsigned char *row)
{
    gathered *g = user;
    const size_t n = litryn_tiff_row_bytes(g->h);
    CHECK(y == g->next++ && (size_t)(y + 1) * n <= sizeof(g->samples));
    memcpy(g->samples + (size_t)y * n, row, n);
    litryn_tiff_rgba(g->h, row, g->rgba + (size_t)y * g->h->width * 4);
    g->size = (size_t)(y + 1) * n;
    return LITRYN_OK;
}

static gathered rows;

/* Decodes bytes within `memory`, expecting nothing left allocated whatever the outcome; the
 * refusal (ADMITTED: decoded into `rows`). */
static litryn_tiff_refusal outcome(const unsigned char *bytes, size_t count, size_t memory,
                                   size_t *peak)
{
    litryn_tiff_header h;
    if (litryn_tiff_header_read(bytes, count, &h) != LITRYN_OK)
    {
        CHECK(h.refusal != LITRYN_TIFF_ADMITTED);
        return h.refusal;
    }
    CHECK(h.extent <= count);
    test_allocator_state state = {0};
    rows.h = &h;
    rows.next = 0;
    rows.size = 0;
    litryn_tiff_refusal why = LITRYN_TIFF_ADMITTED;
    size_t used = 0;
    const litryn_result r = litryn_tiff_decode(test_allocator_make(&state), bytes, count, &h,
                                               memory, gather, &rows, &used, &why);
    CHECK(!state.live_count && !state.metadata_error && used <= memory);
    if (peak)
    {
        *peak = used;
    }
    if (r == LITRYN_OK)
    {
        CHECK(why == LITRYN_TIFF_ADMITTED && rows.next == h.height);
        return LITRYN_TIFF_ADMITTED;
    }
    CHECK(why != LITRYN_TIFF_ADMITTED);
    CHECK(r == (why == LITRYN_TIFF_LIMIT ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT));
    return why;
}

static void conformance(void)
{
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i)
    {
        const expected *e = &fixtures[i];
        const tiff_fixture *f = fixture(e->name);
        CHECK(hex_digest(f->bytes, f->size, e->file));
        litryn_tiff_header h;
        CHECK(litryn_tiff_header_read(f->bytes, f->size, &h) == LITRYN_OK);
        CHECK(h.width == 13 && h.height == 9 && h.colours == e->colours && h.alpha == e->alpha &&
              h.depth == e->depth);
        size_t peak = 0;
        CHECK(outcome(f->bytes, f->size, SIZE_MAX, &peak) == LITRYN_TIFF_ADMITTED);
        if (!hex_digest(rows.samples, rows.size, e->samples))
        {
            fprintf(stderr, "tiff %s: samples differ from those written\n", e->name);
        }
        CHECK(hex_digest(rows.samples, rows.size, e->samples));
        CHECK(hex_digest(rows.rgba, (size_t)h.width * h.height * 4, e->rgba));
        /* The memory bound: exactly the peak decodes, one byte less refuses LIMIT. */
        CHECK(outcome(f->bytes, f->size, peak - 1, NULL) == LITRYN_TIFF_LIMIT);
        CHECK(outcome(f->bytes, f->size, peak, NULL) == LITRYN_TIFF_ADMITTED);
        /* Every allocation failure: OUT_OF_MEMORY, nothing left behind. */
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            size_t used = 0;
            rows.h = &h;
            rows.next = 0;
            const litryn_result r =
                litryn_tiff_decode(test_allocator_make(&failing), f->bytes, f->size, &h, SIZE_MAX,
                                   gather, &rows, &used, NULL);
            CHECK(!failing.live_count && !failing.metadata_error);
            if (r == LITRYN_OK)
            {
                CHECK(fail > 1);
                break;
            }
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
        }
        /* Every cut short of what the header reads refuses as truncated; past it, the picture
         * is whole (a writer may leave bytes after it). */
        for (size_t cut = 4; cut < f->size; ++cut)
        {
            litryn_tiff_header c;
            const litryn_result r = litryn_tiff_header_read(f->bytes, cut, &c);
            CHECK(cut < h.extent ? r != LITRYN_OK && c.refusal == LITRYN_TIFF_TRUNCATED
                                 : r == LITRYN_OK);
        }
    }
    /* The tags beside the picture: EXIF's orientation, the resolution and its unit. */
    litryn_tiff_header h;
    const tiff_fixture *f = fixture("rgb8-oriented.tif");
    CHECK(litryn_tiff_header_read(f->bytes, f->size, &h) == LITRYN_OK && h.orientation == 6 &&
          h.resolution.unit == 1 && h.resolution.x[0] == 300 && h.resolution.x[1] == 1 &&
          h.resolution.y[0] == 150 && h.resolution.y[1] == 1 && !h.profile_length);
    f = fixture("grey8-none.tif");
    CHECK(litryn_tiff_header_read(f->bytes, f->size, &h) == LITRYN_OK && h.orientation == 1 &&
          h.little && !h.tiled && h.chunk_height == 4 && h.down == 3 && h.chunks == 3);
    f = fixture("rgb8-profile.tif");
    CHECK(litryn_tiff_header_read(f->bytes, f->size, &h) == LITRYN_OK && h.profile_length == 296 &&
          !memcmp(f->bytes + h.profile + 36, "acsp", 4));
    f = fixture("rgba8-lzw-planar-tiles.tif");
    CHECK(litryn_tiff_header_read(f->bytes, f->size, &h) == LITRYN_OK && h.tiled && h.planar &&
          h.chunk_width == 16 && h.chunks == 4 && !h.associated && h.predictor == 2);
}

/* Files ImageMagick writes in forms this does not read, each refused for its own reason. */
static void tool_refusals(void)
{
    static const struct
    {
        const char *name;
        litryn_tiff_refusal why;
    } refused[] = {{"refused-jpeg.tif", LITRYN_TIFF_JPEG},
                   {"refused-group4.tif", LITRYN_TIFF_COMPRESSION},
                   {"refused-palette.tif", LITRYN_TIFF_FORM},
                   {"refused-float.tif", LITRYN_TIFF_FORM},
                   {"refused-bilevel.tif", LITRYN_TIFF_FORM}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        const tiff_fixture *f = fixture(refused[i].name);
        CHECK(outcome(f->bytes, f->size, SIZE_MAX, NULL) == refused[i].why);
    }
}

/* A hand-made little-endian TIFF: a grey 4 by 3 picture in one strip after the header, then IFD0
 * with the tags given (sorted by the caller), its strip's offset and count among them. */
typedef struct made
{
    unsigned char bytes[1024];
    size_t size;
} made;

typedef struct tag
{
    uint16_t tag, type;
    uint32_t count, value;
} tag;

static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 255);
    p[1] = (unsigned char)(v >> 8);
}

static void put32(unsigned char *p, uint32_t v)
{
    put16(p, v & 0xffff);
    put16(p + 2, v >> 16);
}

static made make(const tag *tags, size_t n, const unsigned char *data, size_t length)
{
    made m = {{'I', 'I', 42, 0}, 8};
    memcpy(m.bytes + 8, data, length);
    m.size = 8 + length;
    put32(m.bytes + 4, (uint32_t)m.size);
    put16(m.bytes + m.size, (unsigned)n);
    for (size_t i = 0; i < n; ++i)
    {
        unsigned char *e = m.bytes + m.size + 2 + 12 * i;
        put16(e, tags[i].tag);
        put16(e + 2, tags[i].type);
        put32(e + 4, tags[i].count);
        if (tags[i].type == 3 && tags[i].count == 1)
        {
            put16(e + 8, tags[i].value);
        }
        else
        {
            put32(e + 8, tags[i].value);
        }
    }
    m.size += 2 + 12 * n + 4;
    return m;
}

/* The base picture's tags, `compression` and `count` its strip's. */
static made base(unsigned compression, const unsigned char *data, size_t length, uint16_t extra,
                 uint32_t value)
{
    tag tags[10] = {{256, 3, 1, 4},           {257, 3, 1, 3}, {258, 3, 1, 8},
                    {259, 3, 1, compression}, {262, 3, 1, 1}, {273, 4, 1, 8},
                    {277, 3, 1, 1},           {278, 3, 1, 3}, {279, 4, 1, (uint32_t)length}};
    size_t n = 9;
    if (extra)
    {
        tags[n++] = (tag){extra, 3, 1, value};
    }
    /* Sorted by tag. */
    for (size_t i = n - 1; i > 0 && tags[i].tag < tags[i - 1].tag; --i)
    {
        const tag t = tags[i];
        tags[i] = tags[i - 1];
        tags[i - 1] = t;
    }
    return make(tags, n, data, length);
}

static void made_refusals(void)
{
    static const unsigned char picture[12] = {0, 20, 40, 60, 80, 100, 120, 140, 160, 180, 200, 255};
    made m = base(1, picture, 12, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_ADMITTED);
    CHECK(!memcmp(rows.samples, picture, 12));
    /* Too few bytes for an uncompressed strip: no compression could make its rows. */
    m = base(1, picture, 11, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_DAMAGED);

    /* Compressions and forms. */
    static const struct
    {
        uint16_t extra;
        uint32_t value;
        unsigned compression;
        litryn_tiff_refusal why;
    } cases[] = {{0, 0, 6, LITRYN_TIFF_JPEG},
                 {0, 0, 2, LITRYN_TIFF_COMPRESSION},
                 {0, 0, 34925, LITRYN_TIFF_COMPRESSION},
                 {266, 2, 1, LITRYN_TIFF_FORM},
                 {266, 3, 1, LITRYN_TIFF_MALFORMED},
                 {339, 3, 1, LITRYN_TIFF_FORM},
                 {339, 2, 1, LITRYN_TIFF_FORM},
                 {284, 3, 1, LITRYN_TIFF_MALFORMED},
                 {317, 3, 5, LITRYN_TIFF_FORM},
                 {317, 7, 5, LITRYN_TIFF_MALFORMED},
                 {332, 2, 1, LITRYN_TIFF_ADMITTED}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        m = base(cases[i].compression, picture, 12, cases[i].extra, cases[i].value);
        CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == cases[i].why);
    }
    /* Photometrics: a palette, a mask, YCbCr and CIELab are other forms. */
    static const uint32_t photometrics[] = {3, 4, 6, 8, 9, 32844};
    for (size_t i = 0; i < sizeof(photometrics) / sizeof(photometrics[0]); ++i)
    {
        m = base(1, picture, 12, 0, 0);
        put16(m.bytes + 20 + 2 + 12 * 4 + 8, photometrics[i]); /* The fifth entry, 262. */
        CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_FORM);
    }
    /* BigTIFF, a wrong order mark, an IFD before the header's end or with no entries. */
    m = base(1, picture, 12, 0, 0);
    m.bytes[2] = 43;
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_FORM);
    m.bytes[2] = 42;
    m.bytes[0] = 'M';
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) != LITRYN_TIFF_ADMITTED);
    m = base(1, picture, 12, 0, 0);
    put32(m.bytes + 4, 4);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_MALFORMED);
    m = base(1, picture, 12, 0, 0);
    put16(m.bytes + 20, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_MALFORMED);
    /* A strip past the bytes is truncated, wherever the IFD stands. */
    m = base(1, picture, 12, 0, 0);
    put32(m.bytes + 20 + 2 + 12 * 5 + 8, 2000);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_TRUNCATED);
    /* PackBits: a literal run, a repeat, a no-op; a run past the rows is damaged. */
    static const unsigned char packed[] = {3, 1, 2, 3, 4, 0x80, 0xf9, 9};
    m = base(32773, packed, sizeof(packed), 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_ADMITTED);
    static const unsigned char unpacked[12] = {1, 2, 3, 4, 9, 9, 9, 9, 9, 9, 9, 9};
    CHECK(!memcmp(rows.samples, unpacked, 12));
    static const unsigned char overrun[] = {3, 1, 2, 3, 4, 0xf8, 9};
    m = base(32773, overrun, sizeof(overrun), 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_DAMAGED);
    /* LZW: clear, the twelve samples as literals with the codes they make, then EOI; the same
     * stream cut short, with a code not yet made, and in the old style. */
    unsigned char lzw[32] = {0};
    size_t bit = 0;
    unsigned next = 258, width = 9;
    const unsigned codes[] = {256, 0, 20, 40, 60, 80, 100, 120, 140, 160, 180, 200, 255, 257};
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); ++i)
    {
        for (unsigned k = width; k-- > 0; ++bit)
        {
            lzw[bit >> 3] |= (unsigned char)(((codes[i] >> k) & 1u) << (7 - (bit & 7)));
        }
        next += i >= 2 && codes[i] < 256;
        width = next + 1 >= 512 ? 10 : 9;
    }
    const size_t lzw_bytes = (bit + 7) / 8;
    m = base(5, lzw, lzw_bytes, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_ADMITTED);
    CHECK(!memcmp(rows.samples, picture, 12));
    m = base(5, lzw, lzw_bytes - 3, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_DAMAGED);
    unsigned char bad[32];
    memcpy(bad, lzw, sizeof(bad));
    bad[2] |= 0x3f; /* The third code made past the table. */
    m = base(5, bad, lzw_bytes, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_DAMAGED);
    bad[0] = 0;
    bad[1] = 1;
    m = base(5, bad, lzw_bytes, 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_COMPRESSION);
    /* Deflate: a stored block holding the rows, then that stream damaged. */
    unsigned char z[2 + 5 + 12 + 4] = {0x78, 0x01, 1, 12, 0, 0xf3, 0xff};
    memcpy(z + 7, picture, 12);
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < 12; ++i)
    {
        s1 = (s1 + picture[i]) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    const uint32_t adler = s2 << 16 | s1;
    z[19] = (unsigned char)(adler >> 24);
    z[20] = (unsigned char)(adler >> 16);
    z[21] = (unsigned char)(adler >> 8);
    z[22] = (unsigned char)adler;
    m = base(8, z, sizeof(z), 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_ADMITTED);
    CHECK(!memcmp(rows.samples, picture, 12));
    m = base(32946, z, sizeof(z), 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_ADMITTED);
    z[22] ^= 1;
    m = base(8, z, sizeof(z), 0, 0);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_DAMAGED);
    /* An ICC profile's place: tag 34675's bytes. */
    tag tags[10] = {{256, 3, 1, 4},  {257, 3, 1, 3},   {258, 3, 1, 8}, {259, 3, 1, 1},
                    {262, 3, 1, 1},  {273, 4, 1, 8},   {277, 3, 1, 1}, {278, 3, 1, 3},
                    {279, 4, 1, 12}, {34675, 7, 6, 20}};
    unsigned char with_profile[18];
    memcpy(with_profile, picture, 12);
    memcpy(with_profile + 12, "abcdef", 6);
    m = make(tags, 10, with_profile, 18);
    litryn_tiff_header h;
    CHECK(litryn_tiff_header_read(m.bytes, m.size, &h) == LITRYN_OK && h.profile == 20 &&
          h.profile_length == 6 && h.extent == m.size);
    tags[9].count = 600;
    m = make(tags, 10, with_profile, 18);
    CHECK(outcome(m.bytes, m.size, SIZE_MAX, NULL) == LITRYN_TIFF_TRUNCATED);
}

/* Seeded corruptions of every fixture: flipped, zeroed and cut bytes either decode or refuse,
 * never reading out of bounds (sanitizer builds) or leaving memory allocated. */
static void corruptions(void)
{
    static unsigned char copy[4096];
    uint32_t seed = 12345;
    for (size_t i = 0; i < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++i)
    {
        const tiff_fixture *f = &tiff_fixtures[i];
        CHECK(f->size <= sizeof(copy));
        for (unsigned round = 0; round < 400; ++round)
        {
            memcpy(copy, f->bytes, f->size);
            for (unsigned edit = 0; edit < 1 + round % 4; ++edit)
            {
                seed = seed * 1103515245u + 12345u;
                const size_t at = (seed >> 8) % f->size;
                copy[at] = (unsigned char)(round % 3 == 0 ? 0u : copy[at] ^ (1u << (seed % 8)));
            }
            /* A copy on the heap of exactly its size, so a read past it is caught. */
            unsigned char *exact = malloc(f->size);
            CHECK(exact);
            memcpy(exact, copy, f->size);
            (void)outcome(exact, f->size, (size_t)1 << 24, NULL);
            free(exact);
        }
    }
}

int main(void)
{
    conformance();
    tool_refusals();
    made_refusals();
    corruptions();
    puts("PASS tiff: grey, RGB and CMYK at 8 and 16 bits, alpha straight and associated, strips "
         "and tiles, chunky and planar, uncompressed, LZW, Deflate and PackBits with and without "
         "prediction, both byte orders, the first page, as written; every cut, compressions and "
         "forms not read, damaged data, the memory bound, allocation failure and corruption "
         "refused or decoded in bounds");
    return 0;
}
