#ifndef LITRYN_TEST_NATIVE_FONTS_H
#define LITRYN_TEST_NATIVE_FONTS_H

#include <string.h>

static bool read_fixture(const char *path, litryn_vector *out)
{
    FILE *f = fopen(path, "rb");
    CHECK(f);
    CHECK(litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    unsigned char block[4096];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), f)) != 0)
        CHECK(litryn_vector_append(out, block, n) == LITRYN_OK);
    CHECK(!ferror(f) && fclose(f) == 0);
    return true;
}

static bool open_fonts_namespace(test_allocator_state *a, litryn_font_opentype **out,
                                 unsigned ligatures, litryn_u64 identity)
{
    const char *names[] = {"Regular", "Bold", "Italic", "BoldItalic"};
    litryn_vector files[4];
    litryn_font_resource resources[4];
    for (size_t i = 0; i < 4; ++i)
    {
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/dependencies/fonts/tinos/Tinos-%s.ttf",
                         LITRYN_TEST_ROOT, names[i]);
        CHECK(n > 0 && (size_t)n < sizeof(path));
        CHECK(read_fixture(ligatures && i == 0
                               ? (ligatures == 2 ? LITRYN_TEST_ROOT
                                      "/tests/fonts/source-serif/SourceSerif4-Regular.otf"
                                                 : LITRYN_TEST_ROOT
                                      "/tests/fonts/source-serif/SourceSerif4-Regular.ttf")
                               : path,
                           &files[i]));
        resources[i] = (litryn_font_resource){.bytes = files[i].data, .length = files[i].length};
    }
    CHECK(litryn_font_opentype_create(test_allocator_make(a), identity, "Tinos", 5, resources,
                                      (litryn_font_resource_limits){4, 4000000, 8000000},
                                      out) == LITRYN_OK);
    /* Caller buffers are mutable and disappear before shaping/capture. */
    for (size_t i = 0; i < 4; ++i)
    {
        memset(files[i].data, 0, files[i].length);
        litryn_vector_destroy(&files[i]);
    }
    return true;
}

static bool open_fonts(test_allocator_state *a, litryn_font_opentype **out, unsigned ligatures)
{
    return open_fonts_namespace(a, out, ligatures, UINT64_MAX);
}

#endif
