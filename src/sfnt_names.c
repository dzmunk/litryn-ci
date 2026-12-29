#include "sfnt_names.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* -- Reading ------------------------------------------------------------------------------------
 */

static unsigned be16(const unsigned char *p)
{
    return (unsigned)p[0] << 8 | p[1];
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8 & 0xffu);
    p[1] = (unsigned char)(v & 0xffu);
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16 & 0xffu);
    p[2] = (unsigned char)(v >> 8 & 0xffu);
    p[3] = (unsigned char)(v & 0xffu);
}

#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))

/* The table directory: how many tables, each record 16 bytes from byte 12. */
static bool directory(const unsigned char *font, size_t length, size_t *tables)
{
    if (!font || length < 12)
    {
        return false;
    }
    const uint32_t version = be32(font);
    *tables = be16(font + 4);
    return (version == 0x00010000u || version == TAG('O', 'T', 'T', 'O') ||
            version == TAG('t', 'r', 'u', 'e')) &&
           *tables <= (length - 12) / 16;
}

/* Table `tag`'s bytes within the font, or false. */
static bool table(const unsigned char *font, size_t length, uint32_t tag, const unsigned char **at,
                  size_t *size)
{
    size_t tables = 0;
    if (!directory(font, length, &tables))
    {
        return false;
    }
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *r = font + 12 + 16 * i;
        const size_t offset = be32(r + 8);
        const size_t bytes = be32(r + 12);
        if (be32(r) == tag)
        {
            if (offset > length || bytes > length - offset)
            {
                return false;
            }
            *at = font + offset;
            *size = bytes;
            return true;
        }
    }
    return false;
}

/* A name table's records: its count, string storage and whether each lies within it. */
typedef struct name_table
{
    const unsigned char *at;
    size_t size, count, strings;
} name_table;

static bool names_of(const unsigned char *font, size_t length, name_table *n)
{
    if (!table(font, length, TAG('n', 'a', 'm', 'e'), &n->at, &n->size) || n->size < 6)
    {
        return false;
    }
    n->count = be16(n->at + 2);
    n->strings = be16(n->at + 4);
    if (n->count > (n->size - 6) / 12 || n->strings > n->size)
    {
        return false;
    }
    for (size_t i = 0; i < n->count; ++i)
    {
        const unsigned char *r = n->at + 6 + 12 * i;
        const size_t bytes = be16(r + 8);
        const size_t offset = be16(r + 10);
        if (offset > n->size - n->strings || bytes > n->size - n->strings - offset)
        {
            return false;
        }
    }
    return true;
}

/* Record i's string. */
static const unsigned char *name_string(const name_table *n, size_t i, size_t *bytes)
{
    const unsigned char *r = n->at + 6 + 12 * i;
    *bytes = be16(r + 8);
    return n->at + n->strings + be16(r + 10);
}

/* Whether record i is UTF-16BE: Unicode, or Windows Unicode (BMP or full). */
static bool wide_record(const unsigned char *r)
{
    const unsigned platform = be16(r);
    const unsigned encoding = be16(r + 2);
    return platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
}

static unsigned char lower(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c - 'A' + 'a') : c;
}

/* Whether record i's text holds `needle` (lowercase ASCII), ASCII letters compared without case. */
static bool record_holds(const name_table *n, size_t i, const char *needle)
{
    size_t bytes = 0;
    const unsigned char *s = name_string(n, i, &bytes);
    const bool wide = wide_record(n->at + 6 + 12 * i);
    const size_t step = wide ? 2 : 1;
    const size_t units = bytes / step;
    const size_t k = strlen(needle);
    for (size_t start = 0; start + k <= units; ++start)
    {
        size_t j = 0;
        while (j < k)
        {
            const unsigned char *u = s + (start + j) * step;
            if ((wide && u[0]) || lower(u[step - 1]) != (unsigned char)needle[j])
            {
                break;
            }
            ++j;
        }
        if (j == k)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_sfnt_licence_read(const unsigned char *font, size_t length,
                                       litryn_sfnt_licence *out)
{
    name_table n;
    if (!out || !names_of(font, length, &n))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_sfnt_licence l = {.embeddable = true, .subsettable = true, .weight = 400};
    static const char *const ofl[] = {"open font license", "scripts.sil.org/ofl",
                                      "openfontlicense.org"};
    for (size_t i = 0; i < n.count && !l.open_font_licence; ++i)
    {
        const unsigned id = be16(n.at + 6 + 12 * i + 6);
        for (size_t k = 0; (id == 13 || id == 14) && k < sizeof(ofl) / sizeof(ofl[0]); ++k)
        {
            l.open_font_licence = l.open_font_licence || record_holds(&n, i, ofl[k]);
        }
    }
    const unsigned char *os2 = NULL;
    const unsigned char *head = NULL;
    size_t os2_size = 0;
    size_t head_size = 0;
    if (table(font, length, TAG('O', 'S', '/', '2'), &os2, &os2_size) && os2_size >= 10)
    {
        const unsigned type = be16(os2 + 8);
        /* Usage permissions are the low four bits; 2 alone is restricted licence embedding. */
        l.embeddable = (type & 0x000fu) != 0x0002u && !(type & 0x0200u);
        l.subsettable = !(type & 0x0100u);
        l.weight = be16(os2 + 4);
        l.italic = os2_size >= 64 && (be16(os2 + 62) & 1u);
    }
    if (table(font, length, TAG('h', 'e', 'a', 'd'), &head, &head_size) && head_size >= 46)
    {
        l.italic = l.italic || (be16(head + 44) & 2u);
    }
    const unsigned char *fvar = NULL;
    size_t fvar_size = 0;
    l.variable = table(font, length, TAG('f', 'v', 'a', 'r'), &fvar, &fvar_size);
    *out = l;
    return LITRYN_OK;
}

/* The next scalar of a UTF-16BE string from unit *at, a lone surrogate as U+FFFD. */
static uint32_t utf16_next(const unsigned char *s, size_t units, size_t *at)
{
    const uint32_t u = be16(s + 2 * *at);
    ++*at;
    if (u >= 0xd800u && u < 0xdc00u && *at < units)
    {
        const uint32_t low = be16(s + 2 * *at);
        if (low >= 0xdc00u && low < 0xe000u)
        {
            ++*at;
            return 0x10000u + ((u - 0xd800u) << 10) + (low - 0xdc00u);
        }
    }
    return u >= 0xd800u && u < 0xe000u ? 0xfffdu : u;
}

static size_t utf8_put(uint32_t c, unsigned char out[4])
{
    if (c < 0x80u)
    {
        out[0] = (unsigned char)c;
        return 1;
    }
    if (c < 0x800u)
    {
        out[0] = (unsigned char)(0xc0u | c >> 6);
        out[1] = (unsigned char)(0x80u | (c & 0x3fu));
        return 2;
    }
    if (c < 0x10000u)
    {
        out[0] = (unsigned char)(0xe0u | c >> 12);
        out[1] = (unsigned char)(0x80u | (c >> 6 & 0x3fu));
        out[2] = (unsigned char)(0x80u | (c & 0x3fu));
        return 3;
    }
    out[0] = (unsigned char)(0xf0u | c >> 18);
    out[1] = (unsigned char)(0x80u | (c >> 12 & 0x3fu));
    out[2] = (unsigned char)(0x80u | (c >> 6 & 0x3fu));
    out[3] = (unsigned char)(0x80u | (c & 0x3fu));
    return 4;
}

/* Whether record i's text, as UTF-8, is `text`, ASCII letters compared without case. A Mac Roman
 * record compares its ASCII bytes alone. */
static bool record_is(const name_table *n, size_t i, const char *text, size_t length)
{
    size_t bytes = 0;
    const unsigned char *s = name_string(n, i, &bytes);
    const unsigned char *t = (const unsigned char *)text;
    size_t at = 0;
    if (!wide_record(n->at + 6 + 12 * i))
    {
        for (size_t k = 0; k < bytes; ++k)
        {
            if (s[k] >= 0x80u || at >= length || lower(s[k]) != lower(t[at++]))
            {
                return false;
            }
        }
        return at == length;
    }
    for (size_t unit = 0, units = bytes / 2; unit < units;)
    {
        unsigned char encoded[4];
        const size_t k = utf8_put(utf16_next(s, units, &unit), encoded);
        for (size_t j = 0; j < k; ++j)
        {
            if (at >= length || lower(encoded[j]) != lower(t[at++]))
            {
                return false;
            }
        }
    }
    return at == length;
}

/* The record of name `id` a reader takes for the font's own: the Windows English one, else the
 * Mac Roman English one; SIZE_MAX for none. */
static size_t record_of(const name_table *n, unsigned id)
{
    size_t mac = SIZE_MAX;
    for (size_t i = 0; i < n->count; ++i)
    {
        const unsigned char *r = n->at + 6 + 12 * i;
        if (be16(r + 6) != id)
        {
            continue;
        }
        if (be16(r) == 3 && (be16(r + 2) == 1 || be16(r + 2) == 10) && be16(r + 4) == 0x409)
        {
            return i;
        }
        mac = mac == SIZE_MAX && be16(r) == 1 && be16(r + 2) == 0 && be16(r + 4) == 0 ? i : mac;
    }
    return mac;
}

bool litryn_sfnt_family_is(const unsigned char *font, size_t length, const char *family,
                           size_t family_length)
{
    name_table n;
    if (!family || !names_of(font, length, &n))
    {
        return false;
    }
    size_t i = record_of(&n, 16);
    i = i == SIZE_MAX ? record_of(&n, 1) : i;
    return i != SIZE_MAX && record_is(&n, i, family, family_length);
}

/* -- Renaming -----------------------------------------------------------------------------------
 */

/* A record of the new name table: its keys, and its string's bytes (UTF-16BE for a new one). */
typedef struct name_record
{
    unsigned platform, encoding, language, id;
    const unsigned char *bytes;
    size_t length, order;
} name_record;

static int record_order(const void *x, const void *y)
{
    const name_record *a = x;
    const name_record *b = y;
    const unsigned ka[4] = {a->platform, a->encoding, a->language, a->id};
    const unsigned kb[4] = {b->platform, b->encoding, b->language, b->id};
    for (int k = 0; k < 4; ++k)
    {
        if (ka[k] != kb[k])
        {
            return ka[k] < kb[k] ? -1 : 1;
        }
    }
    return (a->order > b->order) - (a->order < b->order);
}

/* Whether name `id` says what the font is called or which of its styles it is. */
static bool naming(unsigned id)
{
    return id == 1 || id == 2 || id == 3 || id == 4 || id == 6 || id == 16 || id == 17 ||
           id == 18 || id == 21 || id == 22 || id == 25;
}

static bool valid_family(const char *family)
{
    size_t n = 0;
    for (; family[n]; ++n)
    {
        const char c = family[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == ' ' || c == '-'))
        {
            return false;
        }
    }
    return n && n <= 40;
}

static uint32_t checksum(const unsigned char *bytes, size_t length)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < length; i += 4)
    {
        unsigned char word[4] = {0, 0, 0, 0};
        memcpy(word, bytes + i, length - i < 4 ? length - i : 4);
        sum += be32(word);
    }
    return sum;
}

static size_t padded(size_t n)
{
    return (n + 3u) & ~(size_t)3u;
}

litryn_result litryn_sfnt_rename(const unsigned char *font, size_t length, const char *family,
                                 const char *style, litryn_vector *out)
{
    size_t tables = 0;
    name_table n;
    const unsigned char *head = NULL;
    size_t head_size = 0;
    if (!out || out->element_size != 1 || !family || !style || !valid_family(family) ||
        (strcmp(style, "Regular") && strcmp(style, "Italic") && strcmp(style, "Bold") &&
         strcmp(style, "Bold Italic")) ||
        !directory(font, length, &tables) || !names_of(font, length, &n) || be16(n.at) != 0 ||
        !table(font, length, TAG('h', 'e', 'a', 'd'), &head, &head_size) || head_size < 12)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The new names, ASCII: family, style, unique, full and PostScript. */
    char full[96];
    char postscript[96];
    size_t p = 0;
    for (const char *c = family; *c; ++c)
    {
        if (*c != ' ')
        {
            postscript[p++] = *c;
        }
    }
    postscript[p++] = '-';
    for (const char *c = style; *c; ++c)
    {
        if (*c != ' ')
        {
            postscript[p++] = *c;
        }
    }
    postscript[p] = '\0';
    memcpy(full, family, strlen(family));
    full[strlen(family)] = ' ';
    memcpy(full + strlen(family) + 1, style, strlen(style) + 1);
    const char *const made[5] = {family, style, full, full, postscript};
    static const unsigned made_ids[5] = {1, 2, 3, 4, 6};
    unsigned char wide[5][192];
    size_t kept = 0;
    for (size_t i = 0; i < n.count; ++i)
    {
        kept += !naming(be16(n.at + 6 + 12 * i + 6));
    }
    const size_t count = kept + 5;
    if (count > 0xffffu)
    {
        return LITRYN_ERROR_LIMIT;
    }
    name_record *records = NULL;
    litryn_result r = litryn_allocate(out->allocator, count * sizeof(name_record),
                                      _Alignof(name_record), (void **)&records);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t at = 0;
    size_t strings = 0;
    for (size_t i = 0; i < n.count; ++i)
    {
        const unsigned char *rec = n.at + 6 + 12 * i;
        if (naming(be16(rec + 6)))
        {
            continue;
        }
        name_record k = {be16(rec), be16(rec + 2), be16(rec + 4), be16(rec + 6), NULL, 0, at};
        k.bytes = name_string(&n, i, &k.length);
        strings += k.length;
        records[at++] = k;
    }
    for (size_t m = 0; m < 5; ++m)
    {
        const size_t units = strlen(made[m]);
        for (size_t u = 0; u < units; ++u)
        {
            wide[m][2 * u] = 0;
            wide[m][2 * u + 1] = (unsigned char)made[m][u];
        }
        records[at] = (name_record){3, 1, 0x409, made_ids[m], wide[m], 2 * units, at};
        strings += 2 * units;
        ++at;
    }
    qsort(records, count, sizeof(name_record), record_order);
    /* Each string's offset is 16 bits from the storage's start. */
    size_t last_offset = 0;
    for (size_t i = 0, offset = 0; i < count; ++i)
    {
        last_offset = offset;
        offset += records[i].length;
    }
    const size_t storage = 6 + 12 * count;
    if (last_offset > 0xffffu || storage > 0xffffu)
    {
        litryn_deallocate(out->allocator, records, count * sizeof(name_record),
                          _Alignof(name_record));
        return LITRYN_ERROR_LIMIT;
    }
    const size_t name_size = storage + strings;
    /* The font's size: its directory, then each table four-byte aligned, the name table new. */
    size_t total = 12 + 16 * tables;
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *rec = font + 12 + 16 * i;
        const size_t bytes = be32(rec) == TAG('n', 'a', 'm', 'e') ? name_size : be32(rec + 12);
        const size_t offset = be32(rec + 8);
        if (offset > length || be32(rec + 12) > length - offset)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (padded(bytes) > SIZE_MAX - total || padded(bytes) < bytes)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        total += r == LITRYN_OK ? padded(bytes) : 0;
    }
    r = r == LITRYN_OK && (total > UINT32_MAX || out->length > SIZE_MAX - total)
            ? LITRYN_ERROR_LIMIT
            : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(out, out->length + total) : r;
    if (r != LITRYN_OK)
    {
        litryn_deallocate(out->allocator, records, count * sizeof(name_record),
                          _Alignof(name_record));
        return r;
    }
    unsigned char *base = (unsigned char *)out->data + out->length;
    memset(base, 0, total);
    memcpy(base, font, 12);
    size_t data = 12 + 16 * tables;
    size_t head_at = 0;
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *rec = font + 12 + 16 * i;
        const uint32_t tag = be32(rec);
        unsigned char *dir = base + 12 + 16 * i;
        size_t bytes = be32(rec + 12);
        if (tag == TAG('n', 'a', 'm', 'e'))
        {
            unsigned char *t = base + data;
            put16(t, 0);
            put16(t + 2, (unsigned)count);
            put16(t + 4, (unsigned)storage);
            for (size_t k = 0, offset = 0; k < count; ++k)
            {
                unsigned char *e = t + 6 + 12 * k;
                put16(e, records[k].platform);
                put16(e + 2, records[k].encoding);
                put16(e + 4, records[k].language);
                put16(e + 6, records[k].id);
                put16(e + 8, (unsigned)records[k].length);
                put16(e + 10, (unsigned)offset);
                memcpy(t + storage + offset, records[k].bytes, records[k].length);
                offset += records[k].length;
            }
            bytes = name_size;
        }
        else
        {
            memcpy(base + data, font + be32(rec + 8), bytes);
        }
        if (tag == TAG('h', 'e', 'a', 'd'))
        {
            head_at = data;
            put32(base + data + 8, 0); /* checkSumAdjustment: zero while the sums are taken. */
        }
        put32(dir, tag);
        put32(dir + 4, checksum(base + data, bytes));
        put32(dir + 8, (uint32_t)data);
        put32(dir + 12, (uint32_t)bytes);
        data += padded(bytes);
    }
    put32(base + head_at + 8, 0xb1b0afbau - checksum(base, total));
    out->length += total;
    litryn_deallocate(out->allocator, records, count * sizeof(name_record), _Alignof(name_record));
    return LITRYN_OK;
}
