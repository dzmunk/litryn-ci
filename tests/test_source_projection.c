#include "source_projection.h"
#include "test.h"

#include <string.h>

/* An atom as the projection shows it: its one unit and its exact source bytes. */
typedef struct test_atom
{
    size_t utf16, byte, length;
} test_atom;

/* The atoms of `p` over `bytes`, read through its public mappings alone: each U+FFFD it shows
 * whose source span [to_byte(unit), to_byte(unit + 1)) is not a genuine U+FFFD. Fills at most
 * `capacity` and returns how many there are; SIZE_MAX when a mapping fails, that of each place in
 * the text to its unit among them. */
static size_t table_atoms(const litryn_source_projection *p, litryn_u64 revision,
                          const void *source, test_atom *out, size_t capacity)
{
    const unsigned char *bytes = source;
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    const unsigned char *text = info.text;
    size_t count = 0;
    for (size_t at = 0, unit = 0; unit < info.utf16_length;)
    {
        const size_t width = text[at] < 0x80 ? 1 : text[at] < 0xe0 ? 2 : text[at] < 0xf0 ? 3 : 4;
        if (litryn_source_projection_text_units(p, at) != unit)
        {
            return SIZE_MAX;
        }
        if (width == 3 && !memcmp(text + at, "\xef\xbf\xbd", 3))
        {
            size_t from = 0, to = 0;
            if (litryn_source_projection_to_byte(p, revision, unit, &from) != LITRYN_OK ||
                litryn_source_projection_to_byte(p, revision, unit + 1, &to) != LITRYN_OK)
            {
                return SIZE_MAX;
            }
            if (to - from != 3 || memcmp(bytes + from, "\xef\xbf\xbd", 3))
            {
                if (count < capacity)
                {
                    out[count] = (test_atom){.utf16 = unit, .byte = from, .length = to - from};
                }
                ++count;
            }
        }
        at += width;
        unit += width == 4 ? 2 : 1;
    }
    return litryn_source_projection_text_units(p, info.text_bytes) == info.utf16_length ? count
                                                                                        : SIZE_MAX;
}

static bool mapping(void)
{
    /* Explicit independent boundary oracle: BOM, ASCII, æ, emoji, CRLF, CR,
     * LF, combining mark, genuine replacement scalar. */
    const unsigned char bytes[] = "\xef\xbb\xbf"
                                  "A\xc3\xa6\xf0\x9f\x98\x80\r\nB\rC\n\xcc\x81\xef\xbf\xbd";
    const unsigned char projected[] = "A\xc3\xa6\xf0\x9f\x98\x80\nB\nC\n\xcc\x81\xef\xbf\xbd";
    const size_t positions[][2] = {{3, 0},  {4, 1},  {6, 2},  {10, 4},  {12, 5}, {13, 6},
                                   {14, 7}, {15, 8}, {16, 9}, {18, 10}, {21, 11}};
    test_allocator_state state = {0};
    litryn_source_projection *p = NULL;
    CHECK(litryn_source_projection_create(test_allocator_make(&state), bytes, sizeof(bytes) - 1, 7,
                                          SIZE_MAX, LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    CHECK(info.bom && info.first_eol == LITRYN_SOURCE_EOL_CRLF && info.utf16_length == 11);
    CHECK(info.text_bytes == sizeof(projected) - 1 &&
          !memcmp(info.text, projected, sizeof(projected)));
    CHECK(info.visited_bytes == 2 * (sizeof(bytes) - 1));
    for (size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i)
    {
        size_t got = SIZE_MAX;
        CHECK(litryn_source_projection_to_byte(p, 7, positions[i][1], &got) == LITRYN_OK);
        CHECK(got == positions[i][0]);
        CHECK(litryn_source_projection_to_utf16(p, 7, positions[i][0], &got) == LITRYN_OK);
        CHECK(got == positions[i][1]);
    }
    /* The least text that shows any stretch of its bytes, the mark's own among them. */
    const size_t mapped = sizeof(positions) / sizeof(positions[0]);
    for (size_t byte = 0; byte < sizeof(bytes); ++byte)
    {
        for (size_t end = byte; end < sizeof(bytes); ++end)
        {
            size_t first = 0;
            size_t last = mapped - 1;
            while (first + 1 < mapped && positions[first + 1][0] <= byte)
            {
                ++first;
            }
            while (last && positions[last - 1][0] >= end)
            {
                --last;
            }
            size_t from = SIZE_MAX;
            size_t to = SIZE_MAX;
            CHECK(litryn_source_projection_shows(p, 7, byte, end - byte, &from, &to) == LITRYN_OK &&
                  from == positions[first][1] && to == positions[last][1]);
        }
    }
    size_t sentinel = 999;
    CHECK(litryn_source_projection_shows(p, 7, 0, sizeof(bytes), &sentinel, &sentinel) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_source_projection_shows(p, 8, 0, 1, &sentinel, &sentinel) ==
              LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_source_projection_to_byte(p, 7, 3, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_utf16(p, 7, 11, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_utf16(p, 7, 0, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_projection_to_byte(p, 8, 0, &sentinel) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(sentinel == 999);
    litryn_source_projection_destroy(p);
    CHECK(!state.live_count && !state.metadata_error);
    for (size_t limit = info.storage_bytes - 1; limit <= info.storage_bytes + 1; ++limit)
    {
        p = NULL;
        const litryn_result r =
            litryn_source_projection_create(test_allocator_make(&state), bytes, sizeof(bytes) - 1,
                                            1, limit, LITRYN_PROJECTION_COPY, &p);
        CHECK(r == (limit < info.storage_bytes ? LITRYN_ERROR_LIMIT : LITRYN_OK));
        litryn_source_projection_destroy(p);
    }
    return true;
}

/* Whether one well-formed UTF-8 scalar other than NUL starts at bytes[at], as Unicode's table of
 * well-formed byte sequences (3-7) has it: the test's own oracle, apart from the decoder. Its
 * length in *out. */
static bool well_formed_at(const unsigned char *bytes, size_t length, size_t at, size_t *out)
{
    static const struct
    {
        unsigned char lead_low, lead_high, second_low, second_high;
        size_t length;
    } forms[] = {
        {0x01, 0x7f, 0, 0, 1},       {0xc2, 0xdf, 0x80, 0xbf, 2}, {0xe0, 0xe0, 0xa0, 0xbf, 3},
        {0xe1, 0xec, 0x80, 0xbf, 3}, {0xed, 0xed, 0x80, 0x9f, 3}, {0xee, 0xef, 0x80, 0xbf, 3},
        {0xf0, 0xf0, 0x90, 0xbf, 4}, {0xf1, 0xf3, 0x80, 0xbf, 4}, {0xf4, 0xf4, 0x80, 0x8f, 4}};

    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); ++f)
    {
        const size_t n = forms[f].length;
        if (bytes[at] < forms[f].lead_low || bytes[at] > forms[f].lead_high || at + n > length)
        {
            continue;
        }
        bool ok = n == 1 ||
                  (bytes[at + 1] >= forms[f].second_low && bytes[at + 1] <= forms[f].second_high);
        for (size_t k = 2; ok && k < n; ++k)
        {
            ok = bytes[at + k] >= 0x80 && bytes[at + k] <= 0xbf;
        }
        *out = n;
        return ok;
    }
    return false;
}

/* Bytes no text holds are atoms: each maximal run of malformed UTF-8 and each NUL, one unit
 * shown as U+FFFD, its exact bytes tabled; no position inside one exists. */
static bool atoms(void)
{
    static const struct
    {
        const char *bytes;
        size_t length;
        const char *text;
        size_t units;
        size_t count;
        size_t atom[3][3]; /* byte, length, unit */
    } rows[] = {
        {"\0", 1, "\xef\xbf\xbd", 1, 1, {{0, 1, 0}}},
        {"\xc0\x80", 2, "\xef\xbf\xbd", 1, 1, {{0, 2, 0}}},
        {"\xed\xa0\x80", 3, "\xef\xbf\xbd", 1, 1, {{0, 3, 0}}},
        {"\xf4\x90\x80\x80", 4, "\xef\xbf\xbd", 1, 1, {{0, 4, 0}}},
        {"\xf0\x9f", 2, "\xef\xbf\xbd", 1, 1, {{0, 2, 0}}},
        {"\x80", 1, "\xef\xbf\xbd", 1, 1, {{0, 1, 0}}},
        {"a\xe9"
         "b",
         3,
         "a\xef\xbf\xbd"
         "b",
         3,
         1,
         {{1, 1, 1}}},
        {"\xe9\xe8", 2, "\xef\xbf\xbd", 1, 1, {{0, 2, 0}}},
        {"\0\0", 2, "\xef\xbf\xbd\xef\xbf\xbd", 2, 2, {{0, 1, 0}, {1, 1, 1}}},
        {"\xe9\0\xe9",
         3,
         "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd",
         3,
         3,
         {{0, 1, 0}, {1, 1, 1}, {2, 1, 2}}},
        {"\xf0\x9f\x98\x80\xe9", 5, "\xf0\x9f\x98\x80\xef\xbf\xbd", 3, 1, {{4, 1, 2}}},
        {"\xef\xbf\xbd\xe9", 4, "\xef\xbf\xbd\xef\xbf\xbd", 2, 1, {{3, 1, 1}}},
        {"\xe0\x80\x41",
         3,
         "\xef\xbf\xbd"
         "A",
         2,
         1,
         {{0, 2, 0}}},
        {"\xef\xbb\xbf\xe9", 4, "\xef\xbf\xbd", 1, 1, {{3, 1, 0}}},
        {"\xe9\r\nx", 4, "\xef\xbf\xbd\nx", 3, 1, {{0, 1, 0}}},
        {"\xc3\xa6\xa6\xc3", 4, "\xc3\xa6\xef\xbf\xbd", 2, 1, {{2, 2, 1}}},
    };

    for (size_t row = 0; row < sizeof(rows) / sizeof(rows[0]); ++row)
    {
        test_allocator_state state = {0};
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(test_allocator_make(&state), rows[row].bytes,
                                              rows[row].length, 3, SIZE_MAX, LITRYN_PROJECTION_COPY,
                                              &p) == LITRYN_OK);
        const litryn_source_projection_info info = litryn_source_projection_get(p);
        CHECK(info.atoms == rows[row].count && info.utf16_length == rows[row].units);
        CHECK(info.text_bytes == strlen(rows[row].text) &&
              !memcmp(info.text, rows[row].text, info.text_bytes));
        test_atom table[4];
        CHECK(table_atoms(p, 3, rows[row].bytes, table, 4) == rows[row].count);
        for (size_t i = 0; i < rows[row].count; ++i)
        {
            const size_t byte = rows[row].atom[i][0], length = rows[row].atom[i][1],
                         unit = rows[row].atom[i][2];
            CHECK(table[i].byte == byte && table[i].length == length && table[i].utf16 == unit);
            size_t got = SIZE_MAX;
            CHECK(litryn_source_projection_to_utf16(p, 3, byte, &got) == LITRYN_OK && got == unit);
            CHECK(litryn_source_projection_to_utf16(p, 3, byte + length, &got) == LITRYN_OK &&
                  got == unit + 1);
            CHECK(litryn_source_projection_to_byte(p, 3, unit, &got) == LITRYN_OK && got == byte);
            CHECK(litryn_source_projection_to_byte(p, 3, unit + 1, &got) == LITRYN_OK &&
                  got == byte + length);
            for (size_t inside = byte + 1; inside < byte + length; ++inside)
            {
                got = SIZE_MAX;
                CHECK(litryn_source_projection_to_utf16(p, 3, inside, &got) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      got == SIZE_MAX);
            }
        }
        litryn_source_projection_destroy(p);
        CHECK(!state.live_count && !state.metadata_error);
    }
    return true;
}

/* A run longer than an atom's 24-bit length is consecutive atoms, each one unit. */
static bool long_run(void)
{
    const size_t most = ((size_t)1 << 24) - 1, n = most + 2;
    void *raw = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), n, 1, &raw) == LITRYN_OK);
    memset(raw, 0x80, n);
    litryn_source_projection *p = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), raw, n, 1, SIZE_MAX,
                                          LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    test_atom table[2];
    CHECK(info.atoms == 2 && info.utf16_length == 2 && table_atoms(p, 1, raw, table, 2) == 2);
    CHECK(table[0].byte == 0 && table[0].length == most && table[0].utf16 == 0 &&
          table[1].byte == most && table[1].length == 2 && table[1].utf16 == 1);
    litryn_source_projection_destroy(p);
    litryn_deallocate(litryn_allocator_system(), raw, n, 1);
    return true;
}

/* Random bytes, most of them the edges of UTF-8's forms: every input opens, its atoms are
 * maximal runs no well-formed scalar starts in (the independent table above), each NUL its own,
 * every other span between boundaries is one well-formed scalar or line ending, and a byte
 * changed shows in the patch. */
static bool atom_fuzz(void)
{
    static const unsigned char alphabet[] = {0x00, 0x0a, 0x0d, 0x41, 0x7f, 0x80, 0x8f, 0x90,
                                             0x9f, 0xa0, 0xbf, 0xc0, 0xc2, 0xdf, 0xe0, 0xe1,
                                             0xed, 0xef, 0xf0, 0xf4, 0xf5, 0xff, 0xbb, 0xbd};
    litryn_u32 random = 20261210u;
    size_t total_atoms = 0;
    for (size_t round = 0; round < 4000; ++round)
    {
        unsigned char bytes[48];
        random = random * 1664525u + 1013904223u;
        const size_t length = (random >> 8) % sizeof(bytes);
        for (size_t i = 0; i < length; ++i)
        {
            random = random * 1664525u + 1013904223u;
            bytes[i] = alphabet[(random >> 8) % sizeof(alphabet)];
        }
        test_allocator_state state = {0};
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(test_allocator_make(&state), bytes, length, 1,
                                              SIZE_MAX, LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
        const litryn_source_projection_info info = litryn_source_projection_get(p);
        total_atoms += info.atoms;
        test_atom table[sizeof(bytes)];
        CHECK(table_atoms(p, 1, bytes, table, sizeof(bytes)) == info.atoms);
        /* Reading the atoms in order, from any one on, gives the table's. */
        for (size_t first = 0; first <= info.atoms; ++first)
        {
            litryn_source_projection_atom read[sizeof(bytes)];
            CHECK(litryn_source_projection_atoms(p, 1, first, info.atoms - first, read) ==
                  LITRYN_OK);
            for (size_t i = first; i < info.atoms; ++i)
            {
                const litryn_source_projection_atom a = read[i - first];
                CHECK(a.utf16 == table[i].utf16 && a.byte == table[i].byte &&
                      a.length == table[i].length);
            }
        }
        litryn_source_projection_atom unread = {.utf16 = 7};
        CHECK(litryn_source_projection_atoms(p, 2, 0, 0, &unread) ==
                  LITRYN_ERROR_REVISION_MISMATCH &&
              litryn_source_projection_atoms(p, 1, info.atoms, 1, &unread) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              unread.utf16 == 7);
        size_t at = info.bom ? 3 : 0;
        size_t next_atom = 0;
        for (size_t unit = 0; unit < info.utf16_length;)
        {
            size_t byte = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 1, unit, &byte) == LITRYN_OK && byte == at);
            const test_atom atom = next_atom < info.atoms ? table[next_atom] : (test_atom){0};
            if (next_atom < info.atoms && atom.utf16 == unit)
            {
                CHECK(atom.byte == at && atom.length);
                for (size_t k = at; k < at + atom.length; ++k)
                {
                    size_t n;
                    CHECK(!well_formed_at(bytes, length, k, &n));
                    CHECK(bytes[k] || atom.length == 1);
                }
                /* Maximal: a run is not followed by an invalid byte but a NUL's. */
                size_t n;
                CHECK(!bytes[at] || at + atom.length == length || !bytes[at + atom.length] ||
                      well_formed_at(bytes, length, at + atom.length, &n));
                at += atom.length;
                ++next_atom;
                ++unit;
                continue;
            }
            size_t n = 1;
            if (bytes[at] == '\r')
            {
                n = at + 1 < length && bytes[at + 1] == '\n' ? 2 : 1;
            }
            else
            {
                CHECK(well_formed_at(bytes, length, at, &n));
            }
            at += n;
            unit += n == 4 ? 2 : 1;
        }
        CHECK(at == length && next_atom == info.atoms);
        /* The same bytes: no patch; one byte changed: a patch over it. */
        litryn_source_projection *q = NULL;
        CHECK(litryn_source_projection_create(test_allocator_make(&state), bytes, length, 2,
                                              SIZE_MAX, LITRYN_PROJECTION_COPY, &q) == LITRYN_OK);
        litryn_source_projection_patch patch;
        CHECK(litryn_source_projection_difference(p, bytes, q, bytes, &patch) == LITRYN_OK &&
              patch.from == patch.to && !patch.inserted);
        litryn_source_projection_destroy(q);
        if (length)
        {
            random = random * 1664525u + 1013904223u;
            const size_t changed = (random >> 8) % length;
            unsigned char original[sizeof(bytes)];
            memcpy(original, bytes, length);
            const unsigned char was = bytes[changed];
            bytes[changed] = alphabet[(random >> 16) % sizeof(alphabet)];
            CHECK(litryn_source_projection_create(test_allocator_make(&state), bytes, length, 2,
                                                  SIZE_MAX, LITRYN_PROJECTION_COPY,
                                                  &q) == LITRYN_OK);
            CHECK(litryn_source_projection_difference(p, original, q, bytes, &patch) == LITRYN_OK);
            /* Shown alike, line endings aside, exactly when text and atoms are equal. */
            const litryn_source_projection_info other = litryn_source_projection_get(q);
            bool same = info.text_bytes == other.text_bytes &&
                        !memcmp(info.text, other.text, info.text_bytes) &&
                        info.atoms == other.atoms;
            test_atom changed_table[sizeof(bytes)];
            CHECK(table_atoms(q, 2, bytes, changed_table, sizeof(bytes)) == other.atoms);
            for (size_t i = 0; same && i < info.atoms; ++i)
            {
                const test_atom x = table[i], y = changed_table[i];
                same = x.utf16 == y.utf16 && x.length == y.length &&
                       !memcmp(original + x.byte, bytes + y.byte, x.length);
            }
            CHECK(same == (patch.from == patch.to && !patch.inserted));
            CHECK(same || bytes[changed] != was);
            litryn_source_projection_destroy(q);
        }
        litryn_source_projection_destroy(p);
        CHECK(!state.live_count && !state.metadata_error);
    }
    printf("projection atom fuzz rounds=4000 atoms=%zu\n", total_atoms);
    return true;
}

static bool failures(void)
{
    test_allocator_state state = {0};
    litryn_source_projection *p = NULL;

    /* Three allocations, and a fourth for the atom table. */
    static const struct
    {
        const char *bytes;
        size_t length, allocations;
    } inputs[] = {{"a", 1, 3}, {"a\xe9\0b", 4, 4}};

    for (size_t input = 0; input < 2; ++input)
    {
        for (size_t fail = 1; fail <= inputs[input].allocations; ++fail)
        {
            state = (test_allocator_state){.fail_on_attempt = fail};
            CHECK(litryn_source_projection_create(
                      test_allocator_make(&state), inputs[input].bytes, inputs[input].length, 1,
                      SIZE_MAX, LITRYN_PROJECTION_COPY, &p) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!p && !state.live_count && !state.metadata_error);
            state.fail_on_attempt = 0;
            CHECK(litryn_source_projection_create(test_allocator_make(&state), inputs[input].bytes,
                                                  inputs[input].length, 1, SIZE_MAX,
                                                  LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
            CHECK(state.attempts == inputs[input].allocations + fail);
            litryn_source_projection_destroy(p);
            p = NULL;
            CHECK(!state.live_count && !state.metadata_error);
        }
    }
    CHECK(litryn_source_projection_create(test_allocator_make(&state), NULL, 0, 1, SIZE_MAX,
                                          LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
    size_t byte = 1;
    CHECK(litryn_source_projection_to_byte(p, 1, 0, &byte) == LITRYN_OK && byte == 0);
    litryn_source_projection_destroy(p);
    return true;
}

static bool insertion(void)
{
    const char *expected[] = {"a\nb\n", "a\r\nb\r\n", "a\rb\r"};
    for (int policy = 0; policy < 3; ++policy)
    {
        unsigned char *out = NULL;
        size_t length = 99;
        unsigned char *empty = (unsigned char *)(uintptr_t)1;
        size_t empty_length = SIZE_MAX;
        test_allocator_state empty_memory = {0};
        CHECK(litryn_source_projection_insert(test_allocator_make(&empty_memory), NULL, 0,
                                              (litryn_source_eol)policy, 0, &empty,
                                              &empty_length) == LITRYN_OK &&
              !empty && !empty_length && !empty_memory.attempts);
        CHECK(litryn_source_projection_insert(litryn_allocator_system(), "a\nb\n", 4,
                                              (litryn_source_eol)policy, 6, &out,
                                              &length) == LITRYN_OK);
        CHECK(length == strlen(expected[policy]) && !memcmp(out, expected[policy], length));
        litryn_deallocate(litryn_allocator_system(), out, length, 1);
        out = NULL;
        CHECK(litryn_source_projection_insert(litryn_allocator_system(), "\r", 1,
                                              (litryn_source_eol)policy, 6, &out,
                                              &length) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!out);
        /* An insertion never makes an atom: malformed UTF-8 and NUL refuse, and what it writes
         * opens with none. */
        static const char *const refused[] = {"\xe9", "a\0", "\xf0\x9f", "\xed\xa0\x80"};
        static const size_t refused_lengths[] = {1, 2, 2, 3};
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(litryn_source_projection_insert(litryn_allocator_system(), refused[i],
                                                  refused_lengths[i], (litryn_source_eol)policy, 6,
                                                  &out, &length) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  !out);
        }
        CHECK(litryn_source_projection_insert(litryn_allocator_system(), "\xc3\xa6\n\xef\xbf\xbd",
                                              6, (litryn_source_eol)policy, 8, &out,
                                              &length) == LITRYN_OK);
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(litryn_allocator_system(), out, length, 1, SIZE_MAX,
                                              LITRYN_PROJECTION_COPY, &p) == LITRYN_OK &&
              !litryn_source_projection_get(p).atoms);
        litryn_source_projection_destroy(p);
        litryn_deallocate(litryn_allocator_system(), out, length, 1);
        out = NULL;
    }
    return true;
}

static bool projection_patches(void)
{
    static const struct
    {
        const char *before;
        const char *after;
        size_t from, to, inserted;
    } rows[] = {
        {"Hello world.", "Hello \\strong{world}.", 6, 11, 14},
        {"A😀Z", "A😁Z", 1, 3, 2},
        {"a\r\nb", "a\rb", 3, 3, 0},
        {"\xef\xbb\xbf"
         "abc",
         "abc", 3, 3, 0},
        {"", "日本", 0, 0, 2},
        {"日本", "", 0, 2, 0},
        {"éx", "êx", 0, 1, 1},
        {"abc", "abc", 3, 3, 0},
        /* Atoms are one unit each, compared by their bytes. */
        {"a\xe9"
         "b",
         "a\xe8"
         "b",
         1, 2, 1},
        {"a\xe9"
         "b",
         "a\xef\xbf\xbd"
         "b",
         1, 2, 1},
        {"a\xef\xbf\xbd"
         "b",
         "a\xe9"
         "b",
         1, 2, 1},
        {"a\xe9"
         "b",
         "ab", 1, 2, 0},
        {"ab",
         "a\xe9"
         "b",
         1, 1, 1},
        {"\xe9x\xe9", "\xe9y\xe9", 1, 2, 1},
        {"\xe9 \xe8", "\xe9 \xe9", 2, 3, 1},
        {"\xe8 \xe9", "\xe9 \xe9", 0, 1, 1},
        {"x\xe9\xe8y", "x\xe9y", 1, 2, 1},
        {"x\xe9y", "x\xe9y", 3, 3, 0},
    };

    test_allocator_state memory = {0};
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_source_projection *a = NULL;
        litryn_source_projection *b = NULL;
        CHECK(litryn_source_projection_create(test_allocator_make(&memory), rows[i].before,
                                              strlen(rows[i].before), 1, SIZE_MAX,
                                              LITRYN_PROJECTION_COPY, &a) == LITRYN_OK);
        CHECK(litryn_source_projection_create(test_allocator_make(&memory), rows[i].after,
                                              strlen(rows[i].after), 2, SIZE_MAX,
                                              LITRYN_PROJECTION_COPY, &b) == LITRYN_OK);
        const size_t allocations = memory.attempts;
        litryn_source_projection_patch patch;
        CHECK(litryn_source_projection_difference(a, rows[i].before, b, rows[i].after, &patch) ==
              LITRYN_OK);
        CHECK(patch.from == rows[i].from && patch.to == rows[i].to &&
              patch.inserted == rows[i].inserted && allocations == memory.attempts);
        /* Linear in the texts compared (an atom shows as three bytes). */
        CHECK(patch.visited_bytes <= 4 * (litryn_source_projection_get(a).text_bytes +
                                          litryn_source_projection_get(b).text_bytes));
        litryn_source_projection_destroy(a);
        litryn_source_projection_destroy(b);
    }
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A text of the first `kinds` tokens, the plain ones first, against where each was put. */
static bool boundary_oracle(size_t kinds)
{
    static const struct
    {
        const char *source;
        const char *shown;
        size_t units;
    } tokens[] = {{"a", "a", 1},
                  {"æ", "æ", 1},
                  {"ø", "ø", 1},
                  {"😀", "😀", 2},
                  {"\r\n", "\n", 1},
                  {"\r", "\n", 1},
                  {"\n", "\n", 1},
                  {"́", "́", 1},
                  {"\t", "\t", 1},
                  {"�", "�", 1},
                  {"\xe9", "\xef\xbf\xbd", 1}};

    char raw[8192] = "\xef\xbb\xbf";
    char shown[8192] = {0};
    size_t bytes[1025];
    size_t units[1025];
    size_t text[1025];
    size_t raw_length = 3;
    size_t shown_length = 0;
    size_t total_units = 0;
    litryn_u32 random = 57;
    for (size_t i = 0; i < 1024; ++i)
    {
        bytes[i] = raw_length;
        units[i] = total_units;
        text[i] = shown_length;
        random = random * 1664525u + 1013904223u;
        size_t token = (random >> 8) % kinds;
        /* Distinct token EOLs must not accidentally coalesce CR + LF. */
        if (raw_length > 3 && raw[raw_length - 1] == '\r' && tokens[token].source[0] == '\n')
        {
            token = 0;
        }
        /* Nor two atoms make one run. */
        if (raw_length > 3 && (unsigned char)raw[raw_length - 1] == 0xe9 && token == 10)
        {
            token = 0;
        }
        const size_t n = strlen(tokens[token].source);
        const size_t m = strlen(tokens[token].shown);
        memcpy(raw + raw_length, tokens[token].source, n);
        memcpy(shown + shown_length, tokens[token].shown, m);
        raw_length += n;
        shown_length += m;
        total_units += tokens[token].units;
    }
    bytes[1024] = raw_length;
    units[1024] = total_units;
    text[1024] = shown_length;
    litryn_source_projection *p = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), raw, raw_length, 17, SIZE_MAX,
                                          LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(p);
    CHECK(info.text_bytes == shown_length && !memcmp(info.text, shown, shown_length));
    for (size_t i = 0; i <= 1024; ++i)
    {
        size_t got = SIZE_MAX;
        CHECK(litryn_source_projection_to_byte(p, 17, units[i], &got) == LITRYN_OK &&
              got == bytes[i]);
        CHECK(litryn_source_projection_to_utf16(p, 17, bytes[i], &got) == LITRYN_OK &&
              got == units[i]);
        CHECK(litryn_source_projection_text_units(p, text[i]) == units[i]);
        if (i < 1024 && units[i + 1] - units[i] == 2)
        {
            got = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 17, units[i] + 1, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  got == SIZE_MAX);
        }
        /* Bytes inside a scalar or a CRLF are no boundary: the whole of it shows them. */
        for (size_t inside = bytes[i] + 1; i < 1024 && inside < bytes[i + 1]; ++inside)
        {
            size_t to = SIZE_MAX;
            got = SIZE_MAX;
            CHECK(litryn_source_projection_to_utf16(p, 17, inside, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  got == SIZE_MAX);
            CHECK(litryn_source_projection_shows(p, 17, inside, 0, &got, &to) == LITRYN_OK &&
                  got == units[i] && to == units[i + 1]);
        }
    }
    size_t past = SIZE_MAX;
    CHECK(litryn_source_projection_to_utf16(p, 17, raw_length + 1, &past) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_source_projection_to_byte(p, 17, total_units + 1, &past) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_source_projection_to_utf16(p, 17, 2, &past) == LITRYN_ERROR_INVALID_ARGUMENT &&
          past == SIZE_MAX);
    printf("projection boundary oracle scalars/EOLs=1024 bytes=%zu retained=%zu visited=%zu\n",
           raw_length, info.storage_bytes, info.visited_bytes);
    litryn_source_projection_destroy(p);
    return true;
}

static bool projection_scaling(void)
{
    const size_t lengths[] = {2, 32, 1024, 32768, 1048576};
    for (size_t row = 0; row < 2 * sizeof(lengths) / sizeof(lengths[0]); ++row)
    {
        /* Plain text, then text with an atom every other byte: the atom table grows with its
         * atoms, within the storage limit and as one more allocation. */
        const bool atoms = row >= sizeof(lengths) / sizeof(lengths[0]);
        const size_t n = lengths[row % (sizeof(lengths) / sizeof(lengths[0]))];
        test_allocator_state memory = {0};
        const litryn_allocator allocator = test_allocator_make(&memory);
        void *raw = NULL;
        CHECK(litryn_allocate(allocator, n, 1, &raw) == LITRYN_OK);
        memset(raw, 'a', n);
        for (size_t i = 1; atoms && i < n; i += 2)
        {
            ((unsigned char *)raw)[i] = 0xe9;
        }
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(allocator, raw, n, 1, 24u * 1024u * 1024u,
                                              LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
        const litryn_source_projection_info info = litryn_source_projection_get(p);
        CHECK(info.utf16_length == n && info.boundaries == n + 1 &&
              info.atoms == (atoms ? n / 2 : 0) && info.text_bytes == (atoms ? 2 * n : n));
        CHECK(atoms ? info.visited_bytes <= 6 * n : info.visited_bytes == 2 * n);
        /* Linear: a U+FFFD of text and one eight-byte record for each atom, its bytes left in the
         * source. */
        CHECK(info.storage_bytes <= 256 + n * (atoms ? 6 : 2));
        const size_t allocations = memory.attempts;
        const size_t positions[] = {0, n / 3, n / 2, n - 1, n};
        for (size_t i = 0; !atoms && i < sizeof(positions) / sizeof(positions[0]); ++i)
        {
            size_t mapped = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 1, positions[i], &mapped) == LITRYN_OK &&
                  mapped == positions[i]);
            CHECK(litryn_source_projection_to_utf16(p, 1, positions[i], &mapped) == LITRYN_OK &&
                  mapped == positions[i]);
        }
        for (size_t i = 0; atoms && i < sizeof(positions) / sizeof(positions[0]); ++i)
        {
            /* Every unit is one byte here, an atom or `a`. */
            size_t mapped = SIZE_MAX;
            CHECK(litryn_source_projection_to_byte(p, 1, positions[i], &mapped) == LITRYN_OK &&
                  mapped == positions[i]);
        }
        CHECK(memory.attempts == allocations);
        litryn_source_projection_destroy(p);
        for (size_t limit = info.storage_bytes - 1; limit <= info.storage_bytes + 1; ++limit)
        {
            p = NULL;
            const litryn_result r = litryn_source_projection_create(allocator, raw, n, 1, limit,
                                                                    LITRYN_PROJECTION_COPY, &p);
            CHECK(limit < info.storage_bytes ? r == LITRYN_ERROR_LIMIT && !p : r == LITRYN_OK);
            litryn_source_projection_destroy(p);
        }
        printf("projection scale bytes=%zu atoms=%zu retained=%zu byte_visits=%zu "
               "owner_allocations=%d query_allocations=0\n",
               n, info.atoms, info.storage_bytes, info.visited_bytes, atoms ? 4 : 3);
        litryn_deallocate(allocator, raw, n, 1);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* 1 MiB of each kind of text, its retained bytes printed: Chinese, Japanese mixing kanji, kana
 * and ASCII words, emoji in groups, and text with every other byte an atom. Each position maps
 * back, checked against the text built alongside. */
static bool script_storage(void)
{
    static const struct
    {
        const char *name, *unit;
        size_t bound; /* retained bytes per source byte, at most */
    } kinds[] = {
        {"chinese", "\xe4\xb8\xad\xe6\x96\x87\xe6\xae\xb5\xe8\x90\xbd", 2},
        {"japanese",
         "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe3\x83\x86\xe3\x82\xad"
         "\xe3\x82\xb9\xe3\x83\x88 and ASCII words\xe3\x80\x81",
         3},
        {"emoji", "\xf0\x9f\x98\x80\xf0\x9f\x98\x83\xf0\x9f\x98\x84\xf0\x9f\x98\x81 ", 3},
        {"half-atom", "a\xe9", 6},
    };

    const size_t n = 1048576;
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k)
    {
        void *memory = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), n, 1, &memory) == LITRYN_OK);
        unsigned char *raw = memory;
        const size_t unit = strlen(kinds[k].unit);
        size_t length = 0;
        while (length + unit <= n)
        {
            memcpy(raw + length, kinds[k].unit, unit);
            length += unit;
        }
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(litryn_allocator_system(), raw, length, 1, SIZE_MAX,
                                              LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
        const litryn_source_projection_info info = litryn_source_projection_get(p);
        /* Every boundary maps both ways, and a byte inside a scalar maps to none. */
        size_t at = 0, units = 0, checked = 0;
        for (size_t step = 0; at < length && step < 4096; ++step)
        {
            size_t width = 1;
            if (!well_formed_at(raw, length, at, &width))
            {
                CHECK(raw[at] == 0xe9); /* An atom of one byte. */
                width = 1;
            }
            size_t got = SIZE_MAX;
            CHECK(litryn_source_projection_to_utf16(p, 1, at, &got) == LITRYN_OK && got == units);
            CHECK(litryn_source_projection_to_byte(p, 1, units, &got) == LITRYN_OK && got == at);
            for (size_t inside = at + 1; inside < at + width; ++inside)
            {
                CHECK(litryn_source_projection_to_utf16(p, 1, inside, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT);
            }
            if (width == 4)
            {
                CHECK(litryn_source_projection_to_byte(p, 1, units + 1, &got) ==
                      LITRYN_ERROR_INVALID_ARGUMENT);
            }
            units += width == 4 ? 2 : 1;
            at += width;
            ++checked;
        }
        size_t end = SIZE_MAX;
        CHECK(litryn_source_projection_to_utf16(p, 1, length, &end) == LITRYN_OK &&
              end == info.utf16_length);
        printf("projection storage %s bytes=%zu retained=%zu per_byte=%.2f\n", kinds[k].name,
               length, info.storage_bytes, (double)info.storage_bytes / (double)length);
        /* A run is a stretch of one width: Chinese text is its text and one run. */
        CHECK(info.storage_bytes <= kinds[k].bound * length + 512);
        CHECK(k || info.storage_bytes <= length + 512);
        (void)checked;
        litryn_source_projection_destroy(p);
        litryn_deallocate(litryn_allocator_system(), raw, n, 1);
    }
    return true;
}

/* Edits of random bytes, most of them the edges of UTF-8's forms, line endings and plain text:
 * each derived projection, from the last one derived, equals the one made whole, and its patch
 * the difference's; a projection derived from a long plain text scans the span about the edit
 * alone; every allocation of a derivation fails in turn with its outputs untouched. */
static bool derived_projections(void)
{
    static const unsigned char alphabet[] = {0x00, 0x0a, 0x0d, 0x41, 0x7f, 0x80, 0x8f, 0x90,
                                             0x9f, 0xa0, 0xbf, 0xc0, 0xc2, 0xdf, 0xe0, 0xe1,
                                             0xed, 0xef, 0xf0, 0xf4, 0xf5, 0xff, 0xbb, 0xbd,
                                             'a',  'b',  ' ',  '\n', 0x0d, 0x0a, 0xd0, 0xb0};
    /* Two-byte steps: scalars, CRLFs and atoms of two bytes share them. */
    static const char *const pairs[] = {"\xd0\xb0", "\xd0\xb1", "\r\n", "\xc3\xa9",
                                        "\xe9\xe9", "\xd0\xb0", "\n",   "\xe9"};
    litryn_u32 random = 20261218u;
    size_t edits = 0;
    for (size_t round = 0; round < 1200; ++round)
    {
        unsigned char buffer[2][96];
        unsigned char *bytes = buffer[0];
        unsigned char *next = buffer[1];
        random = random * 1664525u + 1013904223u;
        size_t length = (random >> 8) % 64;
        /* Plain rounds, BOM rounds, rounds of every form and of two-byte steps. */
        const size_t kind = round % 4;
        for (size_t i = 0; i < length; ++i)
        {
            random = random * 1664525u + 1013904223u;
            bytes[i] = kind == 0 ? alphabet[24 + (random >> 8) % 8]
                                 : alphabet[(random >> 8) % sizeof(alphabet)];
        }
        for (size_t i = 0; kind == 3 && i < length;)
        {
            random = random * 1664525u + 1013904223u;
            const char *pair = pairs[(random >> 8) % 8];
            for (size_t k = 0; pair[k] && i < length; ++k)
            {
                bytes[i++] = (unsigned char)pair[k];
            }
        }
        if (kind == 1 && length >= 3)
        {
            memcpy(bytes, "\xef\xbb\xbf", 3);
        }
        bytes[length] = 0;
        test_allocator_state state = {0};
        const litryn_allocator allocator = test_allocator_make(&state);
        litryn_source_projection *p = NULL;
        CHECK(litryn_source_projection_create(allocator, bytes, length, 1, SIZE_MAX,
                                              LITRYN_PROJECTION_SNAPSHOT, &p) == LITRYN_OK);
        for (litryn_u64 step = 2; step < 10; ++step)
        {
            random = random * 1664525u + 1013904223u;
            const size_t from = length ? (random >> 8) % (length + 1) : 0;
            random = random * 1664525u + 1013904223u;
            const size_t to = from + (random >> 8) % (length - from + 1) % 6;
            random = random * 1664525u + 1013904223u;
            size_t inserted = (random >> 8) % 6;
            if (length - (to - from) + inserted > 64)
            {
                inserted = 0;
            }
            memcpy(next, bytes, from);
            for (size_t i = 0; i < inserted; ++i)
            {
                random = random * 1664525u + 1013904223u;
                next[from + i] = kind == 0   ? alphabet[24 + (random >> 8) % 8]
                                 : kind == 3 ? (unsigned char)pairs[(random >> 8) % 8][0]
                                             : alphabet[(random >> 8) % sizeof(alphabet)];
            }
            memcpy(next + from + inserted, bytes + to, length - to);
            const size_t after = length - (to - from) + inserted;
            next[after] = 0;
            litryn_source_projection *whole = NULL, *derived = NULL;
            CHECK(litryn_source_projection_create(allocator, next, after, step, SIZE_MAX,
                                                  LITRYN_PROJECTION_COPY, &whole) == LITRYN_OK);
            litryn_source_projection_patch expected, patch;
            CHECK(litryn_source_projection_difference(p, bytes, whole, next, &expected) ==
                  LITRYN_OK);
            CHECK(litryn_source_projection_derive(
                      allocator, p, bytes, next, after, from, to, from + inserted, step, SIZE_MAX,
                      LITRYN_PROJECTION_SNAPSHOT, &derived, &patch) == LITRYN_OK);
            if (!litryn_source_projection_equal(derived, whole) || patch.from != expected.from ||
                patch.to != expected.to || patch.inserted != expected.inserted)
            {
                fprintf(stderr, "round %zu step %llu: [%zu, %zu) by %zu of %zu bytes\n", round,
                        (unsigned long long)step, from, to, inserted, length);
            }
            CHECK(litryn_source_projection_equal(derived, whole));
            const litryn_source_projection_info view = litryn_source_projection_get(derived);
            const bool exact = !view.atoms && !memchr(next, '\r', after);
            CHECK(view.copied_bytes <= view.text_bytes && (!exact || !view.copied_bytes));
            CHECK((view.text == next + (view.bom ? 3 : 0)) == exact);
            CHECK(patch.from == expected.from && patch.to == expected.to &&
                  patch.inserted == expected.inserted);
            litryn_source_projection_destroy(whole);
            litryn_source_projection_destroy(p);
            p = derived;
            unsigned char *released = bytes;
            bytes = next;
            next = released;
            length = after;
            ++edits;
        }
        litryn_source_projection_destroy(p);
        CHECK(!state.live_count && !state.metadata_error);
    }

    /* A letter in the middle of a long plain text, with a line ending in each line. */
    enum
    {
        LONG = 1 << 20
    };

    void *memory = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), 2 * LONG + 2, 1, &memory) == LITRYN_OK);
    unsigned char *text = memory, *typed = text + LONG;
    for (size_t i = 0; i < LONG; ++i)
    {
        text[i] = i % 64 == 63 ? '\n' : (unsigned char)('a' + i % 26);
    }
    memcpy(typed, text, LONG / 2);
    typed[LONG / 2] = 'x';
    memcpy(typed + LONG / 2 + 1, text + LONG / 2, LONG / 2);
    typed[LONG + 1] = 0;
    litryn_source_projection *p = NULL, *derived = NULL, *whole = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), text, LONG, 1, SIZE_MAX,
                                          LITRYN_PROJECTION_COPY, &p) == LITRYN_OK);
    litryn_source_projection_patch patch;
    CHECK(litryn_source_projection_derive(
              litryn_allocator_system(), p, text, typed, LONG + 1, LONG / 2, LONG / 2, LONG / 2 + 1,
              2, SIZE_MAX, LITRYN_PROJECTION_SNAPSHOT, &derived, &patch) == LITRYN_OK);
    CHECK(litryn_source_projection_create(litryn_allocator_system(), typed, LONG + 1, 2, SIZE_MAX,
                                          LITRYN_PROJECTION_COPY, &whole) == LITRYN_OK);
    const litryn_source_projection_info info = litryn_source_projection_get(derived);
    CHECK(info.text == typed && !info.copied_bytes &&
          litryn_source_projection_equal(derived, whole) && info.visited_bytes <= 16 &&
          patch.from == LONG / 2 && patch.to == LONG / 2 && patch.inserted == 1 &&
          patch.visited_bytes <= 64);
    litryn_source_projection_destroy(whole);
    /* A buffer without the promised terminator cannot become a snapshot. */
    unsigned char bad[] = {'a', 'b'};
    litryn_source_projection *invalid = NULL;
    CHECK(litryn_source_projection_create(litryn_allocator_system(), bad, 1, 1, SIZE_MAX,
                                          LITRYN_PROJECTION_SNAPSHOT,
                                          &invalid) == LITRYN_ERROR_INVALID_ARGUMENT &&
          !invalid);
    /* Each allocation of the derivation failed in turn: out of memory, the outputs untouched. */
    size_t sites = 0;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_source_projection *sentinel = (litryn_source_projection *)(uintptr_t)1,
                                 *out = sentinel;
        litryn_source_projection_patch untouched = {7, 7, 7, 7}, got = untouched;
        const litryn_result r = litryn_source_projection_derive(
            test_allocator_make(&state), p, text, typed, LONG + 1, LONG / 2, LONG / 2, LONG / 2 + 1,
            2, SIZE_MAX, LITRYN_PROJECTION_COPY, &out, &got);
        if (r == LITRYN_OK)
        {
            CHECK(litryn_source_projection_equal(out, derived));
            litryn_source_projection_destroy(out);
            CHECK(!state.live_count && !state.metadata_error);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && out == sentinel && got.from == 7 &&
              got.visited_bytes == 7 && !state.live_count && !state.metadata_error);
        ++sites;
    }
    litryn_source_projection_destroy(derived);
    /* The same edit with normalized text needs the preserved prefix and suffix. */
    litryn_source_projection *normalized = NULL;
    typed[LONG / 2] = '\r';
    CHECK(litryn_source_projection_derive(
              litryn_allocator_system(), p, text, typed, LONG + 1, LONG / 2, LONG / 2, LONG / 2 + 1,
              2, SIZE_MAX, LITRYN_PROJECTION_SNAPSHOT, &normalized, &patch) == LITRYN_OK);
    const litryn_source_projection_info copied = litryn_source_projection_get(normalized);
    CHECK(copied.text != typed && copied.copied_bytes >= LONG - 8 && copied.copied_bytes < LONG &&
          copied.text[LONG / 2] == '\n');
    litryn_source_projection_destroy(normalized);
    typed[LONG / 2] = 'x';
    litryn_source_projection_destroy(p);
    litryn_deallocate(litryn_allocator_system(), memory, 2 * LONG + 2, 1);
    printf("projection derivations=%zu equal to whole; a letter in %d bytes visits %zu, "
           "%zu allocation sites\n",
           edits, LONG, info.visited_bytes, sites);
    return true;
}

int main(void)
{
    return mapping() && atoms() && long_run() && atom_fuzz() && failures() && insertion() &&
                   projection_patches() && boundary_oracle(4) && boundary_oracle(11) &&
                   projection_scaling() && script_storage() && derived_projections()
               ? 0
               : 1;
}
