#include "typesetting_harfbuzz.h"
#include "litryn/vector.h"
#include "optical_kerning.h"
#include "utf8.h"
#include <hb-ot.h>
#include <hb.h>
#include <limits.h>
#include <string.h>

#if HB_VERSION_MAJOR != 14 || HB_VERSION_MINOR != 5 || HB_VERSION_MICRO != 0
#error "Litryn Unicode-18 typesetting requires exactly HarfBuzz 14.5.0"
#endif

/* The exactly pinned HarfBuzz buffer retains five context scalars per side.
 * Assemble that window from borrowed slices, without copying an entire context.
 * Input context is valid UTF-8 under the generic shaping contract. */
/* The OpenType tag of feature bit `bit` (LITRYN_TYPOGRAPHY_FEATURE_*). */
static hb_tag_t feature_tag(unsigned bit)
{
    static const char tags[][5] = {"liga", "clig", "dlig", "kern", "smcp", "c2sc", "lnum",
                                   "onum", "pnum", "tnum", "frac", "ordn", "swsh"};
    if (bit < LITRYN_TYPOGRAPHY_FEATURE_SS01)
    {
        return HB_TAG(tags[bit][0], tags[bit][1], tags[bit][2], tags[bit][3]);
    }
    if (bit >= LITRYN_TYPOGRAPHY_FEATURE_SUPS)
    {
        return bit == LITRYN_TYPOGRAPHY_FEATURE_SUPS   ? HB_TAG('s', 'u', 'p', 's')
               : bit == LITRYN_TYPOGRAPHY_FEATURE_SUBS ? HB_TAG('s', 'u', 'b', 's')
                                                       : HB_TAG('s', 'i', 'n', 'f');
    }
    const unsigned set = bit - LITRYN_TYPOGRAPHY_FEATURE_SS01 + 1;
    return HB_TAG('s', 's', '0' + set / 10, '0' + set % 10);
}

static void context_tail(unsigned char bytes[20], size_t *used, size_t *scalars,
                         litryn_typesetting_text_slice slice)
{
    size_t end = slice.length;
    while (end != 0 && *scalars < 5)
    {
        size_t start = end - 1;
        while (start != 0 && (slice.bytes[start] & 0xc0U) == 0x80U)
        {
            --start;
        }
        size_t n = end - start;
        if (n > 4 || n > 20 - *used)
        {
            return;
        }
        *used += n;
        memcpy(bytes + 20 - *used, slice.bytes + start, n);
        ++*scalars;
        end = start;
    }
}

static void context_head(unsigned char bytes[20], size_t *used, size_t *scalars,
                         litryn_typesetting_text_slice slice)
{
    size_t start = 0;
    while (start < slice.length && *scalars < 5)
    {
        size_t end = start + 1;
        while (end < slice.length && (slice.bytes[end] & 0xc0U) == 0x80U)
        {
            ++end;
        }
        size_t n = end - start;
        if (n > 4 || n > 20 - *used)
        {
            return;
        }
        memcpy(bytes + *used, slice.bytes + start, n);
        *used += n;
        ++*scalars;
        start = end;
    }
}

static unsigned read16(const unsigned char *data, size_t length, size_t at, bool *valid)
{
    if (at > length || length - at < 2)
    {
        *valid = false;
        return 0;
    }
    return ((unsigned)data[at] << 8) | data[at + 1];
}

static litryn_u32 read32(const unsigned char *data, size_t length, size_t at, bool *valid)
{
    return ((litryn_u32)read16(data, length, at, valid) << 16) |
           read16(data, length, at + 2, valid);
}

static bool has_table(hb_face_t *face, hb_tag_t tag)
{
    hb_blob_t *blob = hb_face_reference_table(face, tag);
    const bool present = hb_blob_get_length(blob) != 0;
    hb_blob_destroy(blob);
    return present;
}

/* The contextual kerning rules of a face whose kerning is local (local_kerning): each rule's
 * input coverage (an offset into GPOS) and how many glyphs its context reaches on either side of
 * its input glyph, counted over glyphs other than marks where it or the lookup it applies skips
 * them. A face with more rules keeps HarfBuzz's own marks. */
#define KERNING_RULES 32

typedef struct kerning_rule
{
    size_t coverage;
    unsigned reach;
    bool skip_marks;
} kerning_rule;

typedef struct kerning
{
    kerning_rule rules[KERNING_RULES];
    unsigned count;
} kerning;

/* The offset of the GPOS lookup at index, its type with an extension's resolved per subtable. */
static bool lookup_offset(const unsigned char *data, size_t length, unsigned index, size_t *out)
{
    bool valid = true;
    const size_t list = read16(data, length, 8, &valid);
    if (!valid || index >= read16(data, length, list, &valid))
    {
        return false;
    }
    *out = list + read16(data, length, list + 2 + 2 * (size_t)index, &valid);
    return valid;
}

static size_t subtable(const unsigned char *data, size_t length, size_t lookup, unsigned i,
                       unsigned *type, bool *valid)
{
    size_t at = lookup + read16(data, length, lookup + 6 + 2 * (size_t)i, valid);
    *type = read16(data, length, lookup, valid);
    if (*type == 9)
    {
        if (read16(data, length, at, valid) != 1)
        {
            *valid = false;
        }
        *type = read16(data, length, at + 2, valid);
        at += read32(data, length, at + 4, valid);
    }
    return at;
}

/* Whether the GPOS lookup at index kerns locally, and how far: pair positioning whose second
 * value format is empty (it adjusts a pair's first glyph from the pair alone; HarfBuzz then moves
 * to the pair's second glyph, never past it; *after 1); single positioning (the glyph alone); or a
 * contextual rule of format 3 whose input is one glyph, every nested lookup applied to that glyph
 * and local itself (added to k with its reach); a contextual rule and its nested lookups skip at
 * most marks (*skip). */
static bool kern_lookup(const unsigned char *data, size_t length, unsigned index, bool nested,
                        kerning *k, unsigned *after, bool *skip)
{
    size_t lookup;
    if (!lookup_offset(data, length, index, &lookup))
    {
        return false;
    }
    bool valid = true;
    const unsigned flag = read16(data, length, lookup + 2, &valid);
    const unsigned subtables = read16(data, length, lookup + 4, &valid);
    /* Ignoring base glyphs or ligatures could reach past any count of letters: a lookup may skip
     * marks only (IgnoreMarks, a mark filtering set or attachment class), so a pair reads the
     * next glyph other than a mark, within its grapheme's neighbour. */
    if (flag & 0x6u)
    {
        return false;
    }
    *skip = (flag & 0xFF18u) != 0;
    *after = 0;
    for (unsigned i = 0; valid && i < subtables; ++i)
    {
        unsigned type;
        const size_t at = subtable(data, length, lookup, i, &type, &valid);
        const unsigned format = read16(data, length, at, &valid);
        if (type == 2 && (format == 1 || format == 2) && read16(data, length, at + 6, &valid) == 0)
        {
            *after = 1;
            continue;
        }
        if (type == 1 && (format == 1 || format == 2))
        {
            continue;
        }
        /* Chained (8) or plain (7) contextual positioning, format 3, its input one glyph. */
        if (nested || format != 3 || (type != 7 && type != 8))
        {
            return false;
        }
        const size_t before = type == 8 ? read16(data, length, at + 2, &valid) : 0;
        const size_t input_at = type == 8 ? at + 4 + 2 * before : at + 2;
        if (read16(data, length, input_at, &valid) != 1)
        {
            return false;
        }
        size_t ahead = 0;
        size_t records = 0;
        if (type == 8)
        {
            ahead = read16(data, length, input_at + 4, &valid);
            records = input_at + 6 + 2 * ahead;
        }
        else
        {
            records = at + 6;
        }
        kerning_rule rule = {.coverage = at + read16(data, length, input_at + 2, &valid),
                             .reach = (unsigned)(before > ahead ? before : ahead),
                             .skip_marks = *skip};
        const unsigned count = read16(data, length, records, &valid);
        for (unsigned r = 0; valid && r < count; ++r)
        {
            unsigned nested_after;
            bool nested_skip;
            if (read16(data, length, records + 2 + 4 * (size_t)r, &valid) != 0 ||
                !kern_lookup(data, length,
                             read16(data, length, records + 4 + 4 * (size_t)r, &valid), true, k,
                             &nested_after, &nested_skip))
            {
                return false;
            }
            if (ahead + nested_after > rule.reach)
            {
                rule.reach = (unsigned)(ahead + nested_after);
            }
            rule.skip_marks |= nested_skip;
        }
        if (k->count == KERNING_RULES || before > 64 || ahead > 64)
        {
            return false;
        }
        k->rules[k->count++] = rule;
    }
    return valid;
}

/* Whether all the kerning HarfBuzz may apply to this face is local (kern_lookup): every lookup of
 * every `kern` feature in GPOS, those its feature variations substitute included, and no legacy or
 * AAT table that could kern or substitute instead (PARAGRAPH_OPTIMIZATION "Reshaped patches"). Its
 * contextual rules go to k; data is the face's GPOS. */
static bool local_kerning(hb_face_t *face, const unsigned char *data, size_t length, kerning *k)
{
    k->count = 0;
    if (has_table(face, HB_TAG('k', 'e', 'r', 'n')) ||
        has_table(face, HB_TAG('k', 'e', 'r', 'x')) ||
        has_table(face, HB_TAG('m', 'o', 'r', 'x')) || has_table(face, HB_TAG('m', 'o', 'r', 't')))
    {
        return false;
    }
    bool valid = true;
    bool any = false;
    const litryn_u32 version = read32(data, length, 0, &valid);
    const litryn_u32 variations =
        version >= 0x10001 && read32(data, length, 10, &valid) != 0
            ? read32(data, length, read32(data, length, 10, &valid) + 4, &valid)
            : 0;
    const hb_tag_t gpos = HB_TAG('G', 'P', 'O', 'S');
    hb_tag_t tags[32];
    unsigned total = 1;
    for (unsigned start = 0; valid && start < total; start += 32)
    {
        unsigned n = 32;
        total = hb_ot_layout_table_get_feature_tags(face, gpos, start, &n, tags);
        for (unsigned f = 0; valid && f < n; ++f)
        {
            if (tags[f] != HB_TAG('k', 'e', 'r', 'n'))
            {
                continue;
            }
            /* The default lookups, then each feature variation's. */
            for (litryn_u32 v = 0; valid && v <= variations; ++v)
            {
                unsigned lookups[32];
                unsigned all = 1;
                for (unsigned from = 0; valid && from < all; from += 32)
                {
                    unsigned m = 32;
                    all = v == 0 ? hb_ot_layout_feature_get_lookups(face, gpos, start + f, from, &m,
                                                                    lookups)
                                 : hb_ot_layout_feature_with_variations_get_lookups(
                                       face, gpos, start + f, v - 1, from, &m, lookups);
                    for (unsigned l = 0; valid && l < m; ++l)
                    {
                        unsigned after;
                        bool skip;
                        valid = kern_lookup(data, length, lookups[l], false, k, &after, &skip);
                        any = true;
                    }
                }
            }
        }
    }
    return valid && any;
}

/* The glyphs an invisible character (a soft hyphen, a word joiner) is set as: the space, which
 * HarfBuzz hides it behind, or the face's own joiner; HB_CODEPOINT_INVALID where it has none. */
typedef struct empty_glyphs
{
    hb_codepoint_t space, joiner;
} empty_glyphs;

/* Whether the glyph is an invisible character's, which kerning passes over: a pair is the glyphs
 * either side of it. */
static bool passed_over(const empty_glyphs *e, const litryn_typesetting_shaper_glyph *g)
{
    return !g->x_advance && !g->x_offset && !g->y_offset &&
           (g->glyph == e->space || g->glyph == e->joiner);
}

/* A font shaped lately: the sub-font shaping sets at one unit per design unit, its face's GPOS
 * and whether its kerning is local, with its rules. The cache holds a reference to the font, so
 * no other font takes its address while it is here. */
typedef struct font_facts
{
    hb_font_t *parent, *font;
    hb_blob_t *gpos;
    empty_glyphs empty;
    bool local;
    kerning rules;
    litryn_u64 number; /* Of the fonts a cache took, which it was: no two have one. */
} font_facts;

#define CACHED_FONTS 8

/* The short texts a cache keeps as shaped, each under everything its glyphs follow from
 * (short_key). A line that ends in a word, or within a kerned pair, has the two or three letters
 * beside its break shaped again, and the same few hundred of them end the words of a whole book.
 * One block of a fixed size: a text it has no room for has them all forgotten. */
enum
{
    SHORT_TEXT = 24,    /* The longest text kept, in bytes. */
    SHORT_STRINGS = 64, /* The longest language and `features` list together. */
    SHORT_TEXTS = 2048,
    SHORT_SLOTS = 2 * SHORT_TEXTS,
    SHORT_KEYS = 8 * SHORT_TEXTS,
    SHORT_GLYPHS = 4 * SHORT_TEXTS
};

typedef struct short_text
{
    litryn_u64 hash;
    litryn_u32 key, words, glyphs, count; /* Its parts of `keys` and `glyphs`. */
} short_text;

typedef struct short_texts
{
    litryn_u32 slots[SHORT_SLOTS]; /* By its hash a text's number from one, zero for none. */
    size_t count, keyed, shaped;   /* Of texts, keys and glyphs, how many are in use. */
    short_text texts[SHORT_TEXTS];
    litryn_u64 keys[SHORT_KEYS];
    litryn_typesetting_shaper_glyph glyphs[SHORT_GLYPHS];
} short_texts;

struct litryn_typesetting_harfbuzz_cache
{
    litryn_allocator allocator;
    hb_buffer_t *buffers[2]; /* Shaped as asked, and without `kern`. */
    litryn_vector features, wire;
    font_facts fonts[CACHED_FONTS];
    size_t next; /* The entry a font not held replaces. */
    litryn_u64 taken;
    short_texts *texts; /* NULL until one is kept. */
};

static void facts_release(font_facts *f)
{
    hb_blob_destroy(f->gpos);
    hb_font_destroy(f->font);
    hb_font_destroy(f->parent);
    *f = (font_facts){0};
}

litryn_result litryn_typesetting_harfbuzz_cache_create(litryn_allocator allocator,
                                                       litryn_typesetting_harfbuzz_cache **out)
{
    if (!litryn_allocator_is_valid(allocator) || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_typesetting_harfbuzz_cache *c = NULL;
    const litryn_result status = litryn_allocate(
        allocator, sizeof(*c), _Alignof(litryn_typesetting_harfbuzz_cache), (void **)&c);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *c = (litryn_typesetting_harfbuzz_cache){.allocator = allocator};
    (void)litryn_vector_init(&c->features, allocator, sizeof(hb_feature_t), _Alignof(hb_feature_t));
    (void)litryn_vector_init(&c->wire, allocator, sizeof(litryn_typesetting_shaper_glyph),
                             _Alignof(litryn_typesetting_shaper_glyph));
    *out = c;
    return LITRYN_OK;
}

void litryn_typesetting_harfbuzz_cache_destroy(litryn_typesetting_harfbuzz_cache *c)
{
    if (c == NULL)
    {
        return;
    }
    hb_buffer_destroy(c->buffers[0]);
    hb_buffer_destroy(c->buffers[1]);
    litryn_vector_destroy(&c->features);
    litryn_vector_destroy(&c->wire);
    if (c->texts)
    {
        litryn_deallocate(c->allocator, c->texts, sizeof(*c->texts), _Alignof(short_texts));
    }
    for (size_t i = 0; i < CACHED_FONTS; ++i)
    {
        facts_release(&c->fonts[i]);
    }
    litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(litryn_typesetting_harfbuzz_cache));
}

/* A buffer as hb_buffer_create makes it: the cache's, reset, when there is one. NULL when
 * HarfBuzz could not make it. */
static hb_buffer_t *buffer_take(litryn_typesetting_harfbuzz_cache *c, size_t which)
{
    if (c && c->buffers[which])
    {
        hb_buffer_reset(c->buffers[which]);
        return c->buffers[which];
    }
    hb_buffer_t *made = hb_buffer_create();
    if (made == hb_buffer_get_empty())
    {
        return NULL;
    }
    if (c)
    {
        c->buffers[which] = made;
    }
    return made;
}

static void buffer_give(const litryn_typesetting_harfbuzz_cache *c, hb_buffer_t *buffer)
{
    if (!c)
    {
        hb_buffer_destroy(buffer);
    }
}

/* parent's facts: the cache's entry, else made into own and, with a cache, kept. False when
 * HarfBuzz could not make the sub-font. Without a cache own is the caller's to release. */
static bool font_lookup(litryn_typesetting_harfbuzz_cache *c, hb_font_t *parent, unsigned upem,
                        font_facts *own, const font_facts **out)
{
    for (size_t i = 0; c && i < CACHED_FONTS; ++i)
    {
        if (c->fonts[i].parent == parent)
        {
            *out = &c->fonts[i];
            return true;
        }
    }
    hb_font_t *font = hb_font_create_sub_font(parent);
    if (font == hb_font_get_empty())
    {
        return false;
    }
    hb_font_set_scale(font, (int)upem, (int)upem);
    hb_font_make_immutable(font);
    font_facts *e = own;
    if (c)
    {
        e = &c->fonts[c->next];
        c->next = (c->next + 1) % CACHED_FONTS;
        facts_release(e);
        e->parent = hb_font_reference(parent);
        e->number = c->taken++;
    }
    e->font = font;
    e->empty = (empty_glyphs){HB_CODEPOINT_INVALID, HB_CODEPOINT_INVALID};
    if (!hb_font_get_nominal_glyph(font, 0x20, &e->empty.space))
    {
        e->empty.space = HB_CODEPOINT_INVALID;
    }
    if (!hb_font_get_nominal_glyph(font, 0x2060, &e->empty.joiner))
    {
        e->empty.joiner = HB_CODEPOINT_INVALID;
    }
    hb_face_t *face = hb_font_get_face(parent);
    e->gpos = hb_face_reference_table(face, HB_TAG('G', 'P', 'O', 'S'));
    unsigned length = 0;
    const unsigned char *data = (const unsigned char *)hb_blob_get_data(e->gpos, &length);
    e->local = local_kerning(face, data, length, &e->rules);
    *out = e;
    return true;
}

/* Whether a coverage table (format 1 or 2) holds glyph. */
static bool covered(const unsigned char *data, size_t length, size_t at, hb_codepoint_t glyph)
{
    bool valid = true;
    const unsigned format = read16(data, length, at, &valid);
    size_t lo = 0;
    size_t hi = read16(data, length, at + 2, &valid);
    const size_t width = format == 1 ? 2 : 6;
    while (valid && (format == 1 || format == 2) && lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t entry = at + 4 + width * mid;
        const unsigned first = read16(data, length, entry, &valid);
        const unsigned last = format == 1 ? first : read16(data, length, entry + 2, &valid);
        if (glyph < first)
        {
            hi = mid;
        }
        else if (glyph > last)
        {
            lo = mid + 1;
        }
        else
        {
            return valid;
        }
    }
    return !valid; /* An unreadable table covers every glyph. */
}

/* Whether a glyph counts for how far a kerning rule reaches. */
static bool reached(hb_face_t *face, const kerning_rule *rule, const empty_glyphs *empty,
                    const litryn_typesetting_shaper_glyph *g)
{
    return !passed_over(empty, g) &&
           !(rule->skip_marks && hb_ot_layout_get_glyph_class(face, (hb_codepoint_t)g->glyph) ==
                                     HB_OT_LAYOUT_GLYPH_CLASS_MARK);
}

/* The boundaries local kerning reads across: before an invisible character, since the glyph ahead
 * of it is kerned with the one after it, and those a contextual rule may (kern_lookup), within
 * reach of each glyph its input covers, in buffer order either way. The glyph at each is unsafe
 * to concatenate. */
static void kerning_hazards(hb_face_t *face, const unsigned char *data, size_t length,
                            const kerning *k, const empty_glyphs *empty,
                            litryn_typesetting_shaper_glyph *glyphs, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (passed_over(empty, &glyphs[i]))
        {
            glyphs[i].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
        }
        for (unsigned r = 0; r < k->count; ++r)
        {
            const kerning_rule *rule = &k->rules[r];
            if (!covered(data, length, rule->coverage, (hb_codepoint_t)glyphs[i].glyph))
            {
                continue;
            }
            size_t lo = i;
            size_t hi = i;
            for (unsigned s = 0; s < rule->reach && lo > 0;)
            {
                s += reached(face, rule, empty, &glyphs[--lo]);
            }
            for (unsigned s = 0; s < rule->reach && hi + 1 < count;)
            {
                s += reached(face, rule, empty, &glyphs[++hi]);
            }
            for (size_t g = lo + 1; g <= hi; ++g)
            {
                glyphs[g].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
        }
    }
}

/* Whether a run's glyphs follow from its own text, whatever stands beside it. HarfBuzz 14.5.0 reads
 * a buffer's context in two places: for the joining of the Arabic shaper, which the universal one
 * borrows (hb-ot-shaper-arabic.cc, arabic_joining), and for the dotted circle under a mark that
 * begins a text (hb-ot-shape.cc, hb_insert_dotted_circle). So: a script it gives the default
 * shaper (hb-ot-shaper.hh, hb_ot_shaper_categorize), and a first character that is no mark. */
static bool stands_alone(const litryn_typesetting_shape_request *q)
{
    static const char scripts[][5] = {"Latn", "Grek", "Cyrl", "Armn", "Geor"};
    size_t script = 0;
    while (script < sizeof(scripts) / sizeof(scripts[0]) &&
           memcmp(q->script.tag, scripts[script], sizeof(q->script.tag)) != 0)
    {
        ++script;
    }
    const unsigned char *text = litryn_typesetting_shape_text(q);
    const size_t first = litryn_utf8_scalar_at(text, q->logical_length);
    return script < sizeof(scripts) / sizeof(scripts[0]) && first &&
           !litryn_typesetting_harfbuzz_mark(litryn_utf8_scalar_of(text, first));
}

/* What the glyphs of a run that stands alone follow from besides its text, its language and its
 * `features` list, which come after it in a short_key. */
typedef struct short_facts
{
    litryn_u64 font, features_on, features_off;
    litryn_typesetting_script script;
    unsigned char direction, beginning, ending, spaced, text, language;
    unsigned short features;
} short_facts;

typedef struct short_key
{
    litryn_u64 words[(sizeof(short_facts) + SHORT_STRINGS + SHORT_TEXT) / sizeof(litryn_u64) + 1];
    size_t count;
    litryn_u64 hash;
} short_key;

/* The key of a request whose glyphs a cache keeps; false for one shaped each time. */
static bool short_key_of(const litryn_typesetting_shape_request *q, litryn_u64 font, short_key *out)
{
    const size_t text = q->logical_length;
    const size_t language = q->key.language.length;
    const size_t features = q->key.features.length;
    if (text > SHORT_TEXT || language > SHORT_STRINGS || features > SHORT_STRINGS - language ||
        !stands_alone(q))
    {
        return false;
    }
    short_facts f;
    memset(&f, 0, sizeof(f)); /* Padding included: keys compare as bytes. */
    f.font = font;
    f.features_on = q->key.features_on;
    f.features_off = q->key.features_off;
    f.script = q->script;
    f.direction = (unsigned char)q->direction;
    f.beginning = q->beginning;
    f.ending = q->ending;
    f.spaced = q->key.tracking.numerator != 0;
    f.text = (unsigned char)text;
    f.language = (unsigned char)language;
    f.features = (unsigned short)features;
    out->count =
        (sizeof(f) + text + language + features + sizeof(litryn_u64) - 1) / sizeof(litryn_u64);
    out->words[out->count - 1] = 0;
    unsigned char *at = (unsigned char *)out->words;
    memcpy(at, &f, sizeof(f));
    memcpy(at + sizeof(f), litryn_typesetting_shape_text(q), text);
    if (language)
    {
        memcpy(at + sizeof(f) + text, q->language, language);
    }
    if (features)
    {
        memcpy(at + sizeof(f) + text + language, q->features, features);
    }
    out->hash = 0;
    for (size_t i = 0; i < out->count; ++i)
    {
        out->hash = (out->hash ^ out->words[i]) * UINT64_C(0x9e3779b97f4a7c15);
        out->hash ^= out->hash >> 32;
    }
    return true;
}

/* The slot of the text a key names, or the empty one it would take. */
static litryn_u32 *short_slot(short_texts *t, const short_key *key)
{
    size_t i = (size_t)key->hash & (SHORT_SLOTS - 1);
    while (t->slots[i])
    {
        const short_text *held = &t->texts[t->slots[i] - 1];
        if (held->hash == key->hash && held->words == key->count &&
            !memcmp(t->keys + held->key, key->words, key->count * sizeof(key->words[0])))
        {
            break;
        }
        i = (i + 1) & (SHORT_SLOTS - 1);
    }
    return &t->slots[i];
}

/* Keeps the glyphs of a text no slot has. */
static litryn_result short_keep(litryn_typesetting_harfbuzz_cache *c, const short_key *key,
                                const litryn_vector *wire)
{
    if (wire->length > SHORT_GLYPHS)
    {
        return LITRYN_OK;
    }
    short_texts *t = c->texts;
    if (!t)
    {
        void *memory = NULL;
        const litryn_result status =
            litryn_allocate(c->allocator, sizeof(*t), _Alignof(short_texts), &memory);
        if (status != LITRYN_OK)
        {
            return status;
        }
        t = c->texts = memory;
        t->count = SHORT_TEXTS; /* Emptied below. */
    }
    if (t->count == SHORT_TEXTS || key->count > SHORT_KEYS - t->keyed ||
        wire->length > SHORT_GLYPHS - t->shaped)
    {
        memset(t->slots, 0, sizeof(t->slots));
        t->count = t->keyed = t->shaped = 0;
    }
    *short_slot(t, key) = (litryn_u32)t->count + 1;
    t->texts[t->count++] = (short_text){.hash = key->hash,
                                        .key = (litryn_u32)t->keyed,
                                        .words = (litryn_u32)key->count,
                                        .glyphs = (litryn_u32)t->shaped,
                                        .count = (litryn_u32)wire->length};
    memcpy(t->keys + t->keyed, key->words, key->count * sizeof(key->words[0]));
    t->keyed += key->count;
    if (wire->length)
    {
        memcpy(t->glyphs + t->shaped, wire->data, wire->length * sizeof(t->glyphs[0]));
        t->shaped += wire->length;
    }
    return LITRYN_OK;
}

/* The request's text, context and properties, as the buffer HarfBuzz shapes. */
static void fill(hb_buffer_t *buffer, const litryn_typesetting_shape_request *request)
{
    const size_t offset = request->logical_start - request->context_start;
    hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_set_direction(
        buffer, request->direction == LITRYN_TYPESETTING_RTL ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    const unsigned char *tag = request->script.tag;
    const hb_tag_t script = ((hb_tag_t)tag[0] << 24) | ((hb_tag_t)tag[1] << 16) |
                            ((hb_tag_t)tag[2] << 8) | (hb_tag_t)tag[3];
    hb_buffer_set_script(buffer, hb_script_from_iso15924_tag(script));
    hb_buffer_set_language(
        buffer, hb_language_from_string(request->language, (int)request->key.language.length));
    hb_buffer_flags_t flags = HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT;
    if (request->beginning)
    {
        flags |= HB_BUFFER_FLAG_BOT;
    }
    if (request->ending)
    {
        flags |= HB_BUFFER_FLAG_EOT;
    }
    hb_buffer_set_flags(buffer, flags);
    /* Separate context slices are a generic buffer facility, not a discretionary
     * policy. Keep original add_utf8 behavior when no extra slices are supplied. */
    if (request->pre_context_count == 0 && request->post_context_count == 0)
    {
        hb_buffer_add_utf8(buffer, (const char *)request->utf8, (int)request->context_length,
                           (unsigned)offset, (int)request->logical_length);
    }
    else
    {
        unsigned char pre[20];
        unsigned char post[20];
        size_t pn = 0;
        size_t ps = 0;
        size_t sn = 0;
        size_t ss = 0;
        context_tail(pre, &pn, &ps, (litryn_typesetting_text_slice){request->utf8, offset});
        for (size_t i = request->pre_context_count; i != 0 && ps < 5; --i)
        {
            context_tail(pre, &pn, &ps, request->pre_context[i - 1]);
        }
        const size_t after = offset + request->logical_length;
        context_head(post, &sn, &ss,
                     (litryn_typesetting_text_slice){request->utf8 + after,
                                                     request->context_length - offset -
                                                         request->logical_length});
        for (size_t i = 0; i < request->post_context_count && ss < 5; ++i)
        {
            context_head(post, &sn, &ss, request->post_context[i]);
        }
        hb_buffer_add_utf8(buffer, (const char *)pre + 20 - pn, (int)pn, (unsigned)pn, 0);
        hb_buffer_add_utf8(buffer, (const char *)litryn_typesetting_shape_text(request),
                           (int)request->logical_length, 0, (int)request->logical_length);
        hb_buffer_add_utf8(buffer, (const char *)post, (int)sn, 0, 0);
    }
    unsigned count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
    for (unsigned i = 0; i < count; ++i)
    {
        if (request->pre_context_count == 0 && request->post_context_count == 0)
        {
            info[i].cluster -= (unsigned)offset;
        }
        /* A tab is shaped as a space, its own cluster; its line sets its advance (LANGUAGE
         * §4). Fonts map no glyph to U+0009. */
        if (info[i].codepoint == '\t')
        {
            info[i].codepoint = ' ';
        }
        /* Letters set as capitals (`caps: all`, synthesized small capitals): each scalar's
         * simple uppercase, one for one, so its cluster stays its source bytes. */
        else if (litryn_typesetting_capitals(&request->key))
        {
            info[i].codepoint = litryn_typesetting_capital(info[i].codepoint);
        }
    }
}

/* A drawing coordinate (design units at the sub-font's scale of one unit per unit) as a whole
 * unit, half away from zero; a static face's are whole already. */
static litryn_i64 unit(float value)
{
    const double v = value;
    if (v > 1e9 || v < -1e9)
    {
        return v > 0 ? (litryn_i64)1e9 : -(litryn_i64)1e9;
    }
    return v >= 0 ? (litryn_i64)(v + 0.5) : -(litryn_i64)(-v + 0.5);
}

static void optical_move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    litryn_optical_outline_move(d, unit(x), unit(y));
}

static void optical_line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    litryn_optical_outline_line(d, unit(x), unit(y));
}

static void optical_quadratic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float cx, float cy,
                              float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    litryn_optical_outline_quadratic(d, unit(cx), unit(cy), unit(x), unit(y));
}

static void optical_cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float ax, float ay,
                          float bx, float by, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    litryn_optical_outline_cubic(d, unit(ax), unit(ay), unit(bx), unit(by), unit(x), unit(y));
}

static void optical_close(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    litryn_optical_outline_close(d);
}

/* A glyph's profile from the cache, else read from its outline at one unit per design unit. */
static litryn_result optical_profile(litryn_optical_cache *cache, hb_draw_funcs_t *functions,
                                     hb_font_t *parent, hb_font_t *font, unsigned upem,
                                     litryn_u32 glyph, const litryn_optical_profile **out)
{
    *out = litryn_optical_cache_find(cache, parent, glyph);
    if (*out)
    {
        return LITRYN_OK;
    }
    litryn_optical_outline outline;
    litryn_optical_outline_begin(&outline, upem);
    litryn_optical_profile profile;
    if (hb_font_draw_glyph_or_fail(font, glyph, functions, &outline))
    {
        litryn_optical_outline_end(&outline, &profile);
    }
    else
    {
        profile = (litryn_optical_profile){0};
    }
    const litryn_result status = litryn_optical_cache_put(cache, parent, glyph, &profile);
    *out = litryn_optical_cache_find(cache, parent, glyph);
    return status;
}

/* `kerning: optical` (LANGUAGE §6, optical_kerning.h): each pair of neighbouring glyphs of
 * different clusters, both advancing and neither offset (marks and positioned glyphs keep their
 * places), moves by its optical adjustment, added to the first glyph's advance; the second is
 * then unsafe to break or concatenate before (the flags mark a cluster's start), so a line ending
 * inside the pair reshapes its halves apart and every other boundary stays as safe as shaped.
 * An invisible character between them (a margin note's stand-in in its line, typesetting's joined
 * runs, is one) is passed over, as the face's own kerning passes over it: the pair is the glyphs
 * either side, and no part may begin with it. Right-to-left runs are left as shaped (joining
 * scripts' letters connect). */
static litryn_result optical_kerning(litryn_optical_cache *cache, hb_font_t *parent,
                                     hb_font_t *font, const empty_glyphs *empty, unsigned upem,
                                     litryn_typesetting_shaper_glyph *glyphs, size_t count)
{
    if (count < 2)
    {
        return LITRYN_OK;
    }
    hb_draw_funcs_t *functions = hb_draw_funcs_create();
    if (functions == NULL || hb_draw_funcs_is_immutable(functions))
    {
        hb_draw_funcs_destroy(functions);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_draw_funcs_set_move_to_func(functions, optical_move, NULL, NULL);
    hb_draw_funcs_set_line_to_func(functions, optical_line, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(functions, optical_quadratic, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(functions, optical_cubic, NULL, NULL);
    hb_draw_funcs_set_close_path_func(functions, optical_close, NULL, NULL);
    hb_draw_funcs_make_immutable(functions);
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i + 1 < count; ++i)
    {
        size_t next = i + 1;
        while (next + 1 < count && passed_over(empty, &glyphs[next]))
        {
            glyphs[next++].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
        }
        litryn_typesetting_shaper_glyph *a = &glyphs[i];
        litryn_typesetting_shaper_glyph *b = &glyphs[next];
        if (a->cluster_start == b->cluster_start || a->x_offset || a->y_offset || b->x_offset ||
            b->y_offset || a->x_advance <= 0 || b->x_advance <= 0)
        {
            continue;
        }
        const litryn_optical_profile *first = NULL;
        const litryn_optical_profile *second = NULL;
        status =
            optical_profile(cache, functions, parent, font, upem, (litryn_u32)a->glyph, &first);
        if (status == LITRYN_OK)
        {
            status = optical_profile(cache, functions, parent, font, upem, (litryn_u32)b->glyph,
                                     &second);
        }
        if (status == LITRYN_OK)
        {
            /* Growing the cache may have moved the first: find it again. */
            first = litryn_optical_cache_find(cache, parent, (litryn_u32)a->glyph);
            const litryn_i32 move = litryn_optical_pair(first, a->x_advance, second, upem);
            if (move != 0)
            {
                /* A flag on a glyph marks the start of its cluster: here, between the two. */
                a->x_advance += move;
                b->flags |=
                    LITRYN_TYPESETTING_UNSAFE_TO_BREAK | LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
        }
    }
    hb_draw_funcs_destroy(functions);
    return status;
}

/* A run whose characters no font holds (LITRYN_TYPESETTING_FACE_LACKS): its face's missing-glyph
 * box, glyph 0, for each of its grapheme clusters, half an em wide in a face that gives it no
 * width. */
static litryn_result boxes(litryn_allocator allocator, const litryn_typesetting_shape_request *q,
                           hb_font_t *font, unsigned upem, litryn_typesetting_emit_fn emit,
                           void *sink)
{
    const hb_position_t given = hb_font_get_glyph_h_advance(font, 0);
    const size_t length = q->logical_length;
    bool *starts = NULL;
    litryn_vector wire;
    litryn_result status =
        litryn_vector_init(&wire, allocator, sizeof(litryn_typesetting_shaper_glyph),
                           _Alignof(litryn_typesetting_shaper_glyph));
    if (status == LITRYN_OK && length)
    {
        status =
            litryn_allocate(allocator, length * sizeof(bool), _Alignof(bool), (void **)&starts);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_typesetting_grapheme_starts(litryn_typesetting_shape_text(q), length, starts);
    }
    for (size_t i = 0; status == LITRYN_OK && i < length; ++i)
    {
        /* A right-to-left run's glyphs come from its end. */
        const size_t at = q->direction == LITRYN_TYPESETTING_RTL ? length - 1 - i : i;
        if (starts[at])
        {
            litryn_typesetting_shaper_glyph glyph;
            memset(&glyph, 0, sizeof glyph);
            glyph.x_advance = given > 0 ? given : (int64_t)(upem / 2);
            glyph.cluster_start = at;
            status = litryn_vector_push(&wire, &glyph, sizeof(glyph));
        }
    }
    if (status == LITRYN_OK)
    {
        status = emit(sink, wire.data, wire.length, upem, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
    }
    if (starts)
    {
        litryn_deallocate(allocator, starts, length * sizeof(bool), _Alignof(bool));
    }
    litryn_vector_destroy(&wire);
    return status;
}

litryn_result litryn_typesetting_harfbuzz_shape(void *user,
                                                const litryn_typesetting_shape_request *request,
                                                litryn_typesetting_emit_fn emit, void *sink,
                                                bool *accepted)
{
    const litryn_typesetting_harfbuzz_context *context = user;
    if (context == NULL || !litryn_allocator_is_valid(context->allocator) || request == NULL ||
        (request->pre_context_count != 0 && request->pre_context == NULL) ||
        (request->post_context_count != 0 && request->post_context == NULL) || emit == NULL ||
        accepted == NULL || request->utf8 == NULL ||
        request->logical_start < request->context_start ||
        request->logical_start - request->context_start > request->context_length ||
        request->logical_length >
            request->context_length - (request->logical_start - request->context_start) ||
        (request->direction != LITRYN_TYPESETTING_LTR &&
         request->direction != LITRYN_TYPESETTING_RTL) ||
        (request->key.language.length != 0 && request->language == NULL) ||
        (request->key.features.length != 0 &&
         !litryn_presentation_features_canonical(request->features, request->key.features.length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < request->pre_context_count; ++i)
    {
        if (request->pre_context[i].length != 0 && request->pre_context[i].bytes == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < request->post_context_count; ++i)
    {
        if (request->post_context[i].length != 0 && request->post_context[i].bytes == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (request->context_length > INT_MAX || request->logical_length > INT_MAX ||
        request->key.language.length > INT_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned major;
    unsigned minor;
    unsigned micro;
    hb_version(&major, &minor, &micro);
    if (major != 14 || minor != 5 || micro != 0 || request->font_token == NULL)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    hb_font_t *parent = request->font_token;
    const unsigned upem = hb_face_get_upem(hb_font_get_face(parent));
    if (upem == 0 || upem > INT_MAX)
    {
        *accepted = false;
        return LITRYN_OK;
    }
    litryn_typesetting_harfbuzz_cache *cache = context->cache;
    font_facts own = {0};
    const font_facts *facts = NULL;
    if (!font_lookup(cache, parent, upem, &own, &facts))
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    short_key key;
    const bool keeps = cache && short_key_of(request, facts->number, &key);
    const litryn_u32 kept = keeps && cache->texts ? *short_slot(cache->texts, &key) : 0;
    if (kept)
    {
        const short_text *held = &cache->texts->texts[kept - 1];
        const litryn_result emitted = emit(sink, cache->texts->glyphs + held->glyphs, held->count,
                                           upem, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        if (emitted == LITRYN_OK)
        {
            *accepted = true;
        }
        return emitted;
    }
    hb_font_t *font = facts->font;
    if (request->face.value & LITRYN_TYPESETTING_FACE_LACKS)
    {
        const litryn_result boxed = boxes(context->allocator, request, font, upem, emit, sink);
        facts_release(&own);
        *accepted = boxed == LITRYN_OK;
        return boxed;
    }
    hb_buffer_t *buffer = buffer_take(cache, 0);
    if (buffer == NULL)
    {
        facts_release(&own);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result status = LITRYN_OK;
    bool shaped = false;
    hb_buffer_t *unkerned = NULL;
    /* The cache's vectors, or this call's own. */
    litryn_vector local_features = {0};
    litryn_vector local_wire = {0};
    litryn_vector *features = cache ? &cache->features : &local_features;
    litryn_vector *wire = cache ? &cache->wire : &local_wire;
    unsigned gpos_length = 0;
    const unsigned char *gpos_data =
        (const unsigned char *)hb_blob_get_data(facts->gpos, &gpos_length);
    const kerning *rules = &facts->rules;
    bool hazard = false;
    fill(buffer, request);
    if (!hb_buffer_allocation_successful(buffer))
    {
        status = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (status == LITRYN_OK)
    {
        /* The OpenType features asked on and off (LANGUAGE §6), the properties' bits and then
         * `features`' list, so a listed tag decides its feature; none shapes as the face's
         * defaults, then four for tracking. The list has no fixed length: the array is the
         * allocator's (one more entry turns `kern` off for the kern-free shaping below). */
        const size_t listed = request->key.features.length / LITRYN_PRESENTATION_FEATURE_BYTES;
        status = cache ? LITRYN_OK
                       : litryn_vector_init(features, context->allocator, sizeof(hb_feature_t),
                                            _Alignof(hb_feature_t));
        litryn_vector_clear(features);
        if (status == LITRYN_OK)
        {
            status = listed > UINT_MAX - LITRYN_TYPOGRAPHY_FEATURE_COUNT - 5
                         ? LITRYN_ERROR_LIMIT
                         : litryn_vector_reserve(features,
                                                 LITRYN_TYPOGRAPHY_FEATURE_COUNT + 4 + listed + 1);
        }
        for (unsigned bit = 0; status == LITRYN_OK && bit < LITRYN_TYPOGRAPHY_FEATURE_COUNT; ++bit)
        {
            const litryn_u64 mask = (litryn_u64)1 << bit;
            if ((request->key.features_on | request->key.features_off) & mask)
            {
                const hb_feature_t feature = {.tag = feature_tag(bit),
                                              .value = (request->key.features_on & mask) ? 1u : 0u,
                                              .start = HB_FEATURE_GLOBAL_START,
                                              .end = HB_FEATURE_GLOBAL_END};
                status = litryn_vector_append(features, &feature, 1);
            }
        }
        for (size_t i = 0; status == LITRYN_OK && i < listed; ++i)
        {
            const unsigned char *entry = request->features + i * LITRYN_PRESENTATION_FEATURE_BYTES;
            const hb_feature_t feature = {.tag = HB_TAG(entry[1], entry[2], entry[3], entry[4]),
                                          .value = entry[0] == '+' ? 1u : 0u,
                                          .start = HB_FEATURE_GLOBAL_START,
                                          .end = HB_FEATURE_GLOBAL_END};
            status = litryn_vector_append(features, &feature, 1);
        }
        /* Letters spaced apart by fixed letter spacing (`tracking`) take no optional ligature
         * (CSS Text 3 §8.2): liga, clig, dlig and hlig off after everything else, so neither a
         * property nor `features` turns them back on. Required ligatures (rlig), contextual forms
         * and kerning stay, and a cluster the face forms whole stays one. */
        static const hb_tag_t optional[] = {HB_TAG('l', 'i', 'g', 'a'), HB_TAG('c', 'l', 'i', 'g'),
                                            HB_TAG('d', 'l', 'i', 'g'), HB_TAG('h', 'l', 'i', 'g')};
        for (size_t i = 0; status == LITRYN_OK && request->key.tracking.numerator && i < 4; ++i)
        {
            const hb_feature_t feature = {.tag = optional[i],
                                          .value = 0,
                                          .start = HB_FEATURE_GLOBAL_START,
                                          .end = HB_FEATURE_GLOBAL_END};
            status = litryn_vector_append(features, &feature, 1);
        }
        if (status == LITRYN_OK)
        {
            shaped = hb_shape_full(font, buffer, features->length ? features->data : NULL,
                                   (unsigned)features->length, NULL) != 0;
        }
        if (!hb_buffer_allocation_successful(buffer))
        {
            status = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        /* Local kerning (local_kerning) changes no glyph and reads a bounded context: the same
         * text shaped without it marks where the rest of shaping examined across a boundary,
         * and those marks with the reach of the kerning itself (kerning_hazards) are the
         * concatenation hazards. Taken where the `kerning` property leaves `kern` on; `kerning:
         * optical` turns it off, keeping HarfBuzz's marks, and marks its own pairs below. */
        const litryn_u64 kern = (litryn_u64)1 << LITRYN_TYPOGRAPHY_FEATURE_KERN;
        if (status == LITRYN_OK && shaped && !(request->key.features_off & kern))
        {
            hazard = facts->local;
        }
        if (hazard)
        {
            unkerned = buffer_take(cache, 1);
            if (unkerned == NULL)
            {
                status = LITRYN_ERROR_OUT_OF_MEMORY;
            }
            else
            {
                fill(unkerned, request);
                const hb_feature_t off = {.tag = HB_TAG('k', 'e', 'r', 'n'),
                                          .value = 0,
                                          .start = HB_FEATURE_GLOBAL_START,
                                          .end = HB_FEATURE_GLOBAL_END};
                status = litryn_vector_append(features, &off, 1);
                if (status == LITRYN_OK && hb_buffer_allocation_successful(unkerned) &&
                    !hb_shape_full(font, unkerned, features->data, (unsigned)features->length,
                                   NULL))
                {
                    buffer_give(cache, unkerned);
                    unkerned = NULL;
                }
                if (unkerned && !hb_buffer_allocation_successful(unkerned))
                {
                    status = LITRYN_ERROR_OUT_OF_MEMORY;
                }
            }
        }
    }
    unsigned count = 0;
    const hb_glyph_info_t *plain = NULL;
    if (status == LITRYN_OK && shaped && unkerned)
    {
        unsigned n = 0;
        plain = hb_buffer_get_glyph_infos(unkerned, &n);
        (void)hb_buffer_get_glyph_infos(buffer, &count);
        if (n != count)
        {
            plain = NULL;
        }
    }
    if (status == LITRYN_OK && shaped)
    {
        const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
        for (unsigned i = 0; plain && i < count; ++i)
        {
            if (plain[i].codepoint != info[i].codepoint || plain[i].cluster != info[i].cluster)
            {
                plain = NULL; /* Not the same glyphs: kerning's own marks stand. */
            }
        }
        const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, NULL);
        if (!hb_buffer_allocation_successful(buffer))
        {
            status = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        if (status == LITRYN_OK && !cache)
        {
            status = litryn_vector_init(wire, context->allocator,
                                        sizeof(litryn_typesetting_shaper_glyph),
                                        _Alignof(litryn_typesetting_shaper_glyph));
        }
        litryn_vector_clear(wire);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve(wire, count);
        }
        for (unsigned i = 0; status == LITRYN_OK && i < count; ++i)
        {
            /* Cleared whole, padding included, so equal glyphs copy as equal bytes. */
            litryn_typesetting_shaper_glyph glyph;
            memset(&glyph, 0, sizeof glyph);
            glyph.glyph = info[i].codepoint;
            glyph.cluster_start = info[i].cluster;
            glyph.x_advance = positions[i].x_advance;
            glyph.y_advance = positions[i].y_advance;
            glyph.x_offset = positions[i].x_offset;
            glyph.y_offset = positions[i].y_offset;
            glyph.flags =
                (hb_glyph_info_get_glyph_flags(&info[i]) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0
                    ? LITRYN_TYPESETTING_UNSAFE_TO_BREAK
                    : 0;
            /* Unsafe to break stays unsafe to concatenate, as HarfBuzz marks it, except under
             * local kerning in a left-to-right run: a kerned pair there moves its first glyph by
             * the two glyphs alone, which the kern-free marks keep on either side of a splice
             * (PARAGRAPH_OPTIMIZATION "Reshaped patches"). A right-to-left run keeps the marks:
             * HarfBuzz may reverse it before positioning, so which glyph a pair moves is not
             * proved there. */
            if ((hb_glyph_info_get_glyph_flags(plain ? &plain[i] : &info[i]) &
                 HB_GLYPH_FLAG_UNSAFE_TO_CONCAT) != 0 ||
                ((!plain || request->direction != LITRYN_TYPESETTING_LTR) &&
                 (glyph.flags & LITRYN_TYPESETTING_UNSAFE_TO_BREAK)))
            {
                glyph.flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
            }
            status = litryn_vector_push(wire, &glyph, sizeof(glyph));
        }
        if (status == LITRYN_OK && plain)
        {
            kerning_hazards(hb_font_get_face(parent), gpos_data, gpos_length, rules, &facts->empty,
                            wire->data, wire->length);
        }
        if (status == LITRYN_OK &&
            (request->key.features_on >> LITRYN_TYPOGRAPHY_FEATURE_OPTICAL & 1u) &&
            request->direction == LITRYN_TYPESETTING_LTR)
        {
            litryn_optical_cache local;
            litryn_optical_cache_init(&local, context->allocator);
            status = optical_kerning(context->optical ? context->optical : &local, parent, font,
                                     &facts->empty, upem, wire->data, wire->length);
            litryn_optical_cache_destroy(&local);
        }
        if (status == LITRYN_OK && keeps)
        {
            status = short_keep(cache, &key, wire);
        }
        if (status == LITRYN_OK)
        {
            status =
                emit(sink, wire->data, wire->length, upem, LITRYN_TYPESETTING_CONCAT_SAFETY_VALID);
        }
    }
    litryn_vector_destroy(&local_wire);
    litryn_vector_destroy(&local_features);
    if (unkerned)
    {
        buffer_give(cache, unkerned);
    }
    buffer_give(cache, buffer);
    facts_release(&own);
    if (status == LITRYN_OK)
    {
        *accepted = shaped;
    }
    return status;
}

bool litryn_typesetting_harfbuzz_mark(litryn_u32 scalar)
{
    const hb_unicode_general_category_t category =
        hb_unicode_general_category(hb_unicode_funcs_get_default(), scalar);
    return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
           category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
           category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK;
}
