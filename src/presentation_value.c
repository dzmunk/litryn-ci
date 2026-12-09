#include "presentation_value.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

bool litryn_presentation_valid_text(const unsigned char *bytes, size_t length, bool family,
                                    size_t *visited)
{
    if (visited != NULL)
    {
        *visited = 0;
    }
    if (length != 0 && bytes == NULL)
    {
        return false;
    }
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        if (visited != NULL)
        {
            *visited = i + 1;
        }
        if (litryn_utf8_decode_byte(&decoder, bytes[i]) && family)
        {
            const litryn_u32 scalar = litryn_utf8_decoded_scalar(&decoder);
            if (scalar < 0x20u || scalar == 0x7fu)
            {
                return false;
            }
        }
        if (!decoder.valid)
        {
            return false;
        }
    }
    return decoder.have == 0;
}

bool litryn_presentation_family_list(const unsigned char *bytes, size_t length, size_t *visited)
{
    size_t at = 0, seen = 0;
    if (visited)
    {
        *visited = 0;
    }
    while (at <= length && length)
    {
        const unsigned char *end = memchr(bytes + at, LITRYN_FONT_FAMILY_SEPARATOR, length - at);
        const size_t name = end ? (size_t)(end - (bytes + at)) : length - at;
        size_t read = 0;
        const bool valid = name && litryn_presentation_valid_text(bytes + at, name, true, &read);
        seen += read + (end != NULL);
        if (visited)
        {
            *visited = seen;
        }
        if (!valid)
        {
            return false;
        }
        at += name + 1;
    }
    return length != 0;
}

bool litryn_presentation_language(unsigned char *bytes, size_t length)
{
    size_t subtag = 0;
    bool first = true;
    for (size_t i = 0; i < length; ++i)
    {
        unsigned char c = bytes[i];
        if (c == '-')
        {
            if (subtag == 0)
            {
                return false;
            }
            first = false;
            subtag = 0;
            continue;
        }
        if (c >= 'A' && c <= 'Z')
        {
            c = (unsigned char)(c + ('a' - 'A'));
        }
        if (!((c >= 'a' && c <= 'z') || (!first && c >= '0' && c <= '9')) || ++subtag > 8)
        {
            return false;
        }
        bytes[i] = c;
    }
    return subtag != 0;
}

static const char *const text_names[] = {"font-family",
                                         "font-size",
                                         "language",
                                         "font-weight",
                                         "italic",
                                         "underline",
                                         "overline",
                                         "color",
                                         "caps",
                                         "figures",
                                         "figure-spacing",
                                         "ligatures",
                                         "discretionary-ligatures",
                                         "kerning",
                                         "fractions",
                                         "ordinals",
                                         "swash",
                                         "stylistic-sets",
                                         "tracking",
                                         "math-font",
                                         "strike",
                                         "overprint",
                                         "text-stroke",
                                         "baseline-shift",
                                         "horizontal-scale",
                                         "vertical-scale",
                                         "slant",
                                         "font-width",
                                         "features"};
static const char *const paragraph_names[] = {"leading",
                                              "space-before",
                                              "space-after",
                                              "break-before",
                                              "keep-with-next",
                                              "orphans",
                                              "widows",
                                              "start-indent",
                                              "tab-size",
                                              "tab-stops",
                                              "drop-cap",
                                              "drop-cap-letters",
                                              "drop-cap-style",
                                              "first-indent",
                                              "end-indent",
                                              "split",
                                              "split-gutter",
                                              "span",
                                              "first-line-style",
                                              "baseline-grid-align",
                                              "marker",
                                              "marker-gap",
                                              "hyphenate-min-word",
                                              "hyphenate-before",
                                              "hyphenate-after",
                                              "hyphenate-limit",
                                              "hyphenate-capitalized",
                                              "hyphenate-zone",
                                              "keep-together",
                                              "indent-after",
                                              "balance-lines",
                                              "hyphenate-across"};
static const char *const composition_names[] = {"composer",     "align",         "hyphenate",
                                                "word-spacing", "glyph-scaling", "letter-spacing",
                                                "protrusion",   "scoring",       "direction"};
static const char *const counter_names[] = {"numbering", "mark-style", "label-style", "reset-at",
                                            "label-separator"};
static const char *const box_names[] = {"fill", "stroke", "corner", "inset", "box-width"};
static const char *const object_names[] = {"columns",  "gutter",   "opacity", "blend",
                                           "shadow",   "glow",     "feather", "wrap",
                                           "wrap-gap", "wrap-side"};

litryn_presentation_property litryn_presentation_property_name(const unsigned char *bytes,
                                                               size_t length)
{
    /* `font-weight` (a whole number from 1 to 1000) and `italic` are the weight and style. */
    const char *const *names = text_names;
    if (bytes != NULL)
    {
        for (size_t i = 0; i < LITRYN_PRESENTATION_PROPERTY_COUNT; ++i)
        {
            if (strlen(names[i]) == length && memcmp(bytes, names[i], length) == 0)
            {
                return (litryn_presentation_property)i;
            }
        }
    }
    return LITRYN_PRESENTATION_PROPERTY_COUNT;
}

const char *litryn_property_name(litryn_property_class kind, size_t index)
{
    const char *const *names = kind == LITRYN_PROPERTY_TEXT          ? text_names
                               : kind == LITRYN_PROPERTY_PARAGRAPH   ? paragraph_names
                               : kind == LITRYN_PROPERTY_COMPOSITION ? composition_names
                               : kind == LITRYN_PROPERTY_COUNTER     ? counter_names
                               : kind == LITRYN_PROPERTY_BOX         ? box_names
                               : kind == LITRYN_PROPERTY_OBJECT      ? object_names
                                                                     : NULL;
    const size_t count =
        kind == LITRYN_PROPERTY_TEXT        ? sizeof(text_names) / sizeof(*text_names)
        : kind == LITRYN_PROPERTY_PARAGRAPH ? sizeof(paragraph_names) / sizeof(*paragraph_names)
        : kind == LITRYN_PROPERTY_COMPOSITION
            ? sizeof(composition_names) / sizeof(*composition_names)
        : kind == LITRYN_PROPERTY_COUNTER ? sizeof(counter_names) / sizeof(*counter_names)
        : kind == LITRYN_PROPERTY_BOX     ? sizeof(box_names) / sizeof(*box_names)
        : kind == LITRYN_PROPERTY_OBJECT  ? sizeof(object_names) / sizeof(*object_names)
                                          : 0;
    return names && index < count ? names[index] : NULL;
}

static const char *const identifying_names[] = {"level", "kind"};
static const char *const element_names[] = {
    "id",       "x",        "y",           "width",        "height",
    "area",     "through",  "anchor",      "alt",          "layer",
    "file",     "start",    "header-rows", "footer-rows",  "column-widths",
    "style",    "to",       "of",          "show",         "which",
    "from",     "contents", "depth",       "page-numbers", "sha256",
    "row-span", "shape",    "along",       "pdf-page",     "pdf-box"};

litryn_option_class litryn_option_class_of(const unsigned char *bytes, size_t length)
{
    for (size_t i = 0; bytes && i < sizeof(identifying_names) / sizeof(*identifying_names); ++i)
    {
        if (strlen(identifying_names[i]) == length && !memcmp(bytes, identifying_names[i], length))
        {
            return LITRYN_OPTION_IDENTIFYING;
        }
    }
    for (size_t i = 0; bytes && i < sizeof(element_names) / sizeof(*element_names); ++i)
    {
        if (strlen(element_names[i]) == length && !memcmp(bytes, element_names[i], length))
        {
            return LITRYN_OPTION_ELEMENT;
        }
    }
    return LITRYN_OPTION_OTHER;
}

litryn_property_class litryn_property_class_of(const unsigned char *bytes, size_t length)
{
    if (bytes == NULL)
    {
        return LITRYN_PROPERTY_UNKNOWN;
    }
    for (litryn_property_class kind = LITRYN_PROPERTY_TEXT; kind <= LITRYN_PROPERTY_OBJECT; ++kind)
    {
        for (size_t i = 0; litryn_property_name(kind, i); ++i)
        {
            const char *name = litryn_property_name(kind, i);
            if (strlen(name) == length && memcmp(bytes, name, length) == 0)
            {
                return kind;
            }
        }
    }
    return LITRYN_PROPERTY_UNKNOWN;
}

bool litryn_presentation_choice(litryn_presentation_property property, const unsigned char *bytes,
                                size_t length, unsigned *index)
{
    static const struct
    {
        litryn_presentation_property property;
        const char *words[4];
    } choices[] = {
        {LITRYN_PRESENTATION_CAPS, {"default", "small", "all-small", "all"}},
        {LITRYN_PRESENTATION_FIGURES, {"default", "lining", "oldstyle"}},
        {LITRYN_PRESENTATION_FIGURE_SPACING, {"default", "proportional", "tabular"}},
        {LITRYN_PRESENTATION_KERNING, {"metrics", "none", "optical", NULL}},
    };

    for (size_t i = 0; bytes && i < sizeof(choices) / sizeof(*choices); ++i)
    {
        for (unsigned k = 0; choices[i].property == property && k < 4 && choices[i].words[k]; ++k)
        {
            if (strlen(choices[i].words[k]) == length &&
                !memcmp(choices[i].words[k], bytes, length))
            {
                *index = k;
                return true;
            }
        }
    }
    return false;
}

/* The property that sets a feature tag (`ligatures` for `liga` and `clig`, `stylistic-sets` for
 * `ss01`…`ss20`, …), or LITRYN_PRESENTATION_PROPERTY_COUNT for a tag no property owns. The prose
 * scripts' `sups`, `subs` and `sinf` give LITRYN_PRESENTATION_FEATURES: shaping alone sets them. */
static litryn_presentation_property litryn_presentation_feature_owner(const unsigned char tag[4])
{
    static const struct
    {
        char tag[5];
        litryn_presentation_property owner;
    } owned[] = {{"smcp", LITRYN_PRESENTATION_CAPS},
                 {"c2sc", LITRYN_PRESENTATION_CAPS},
                 {"lnum", LITRYN_PRESENTATION_FIGURES},
                 {"onum", LITRYN_PRESENTATION_FIGURES},
                 {"pnum", LITRYN_PRESENTATION_FIGURE_SPACING},
                 {"tnum", LITRYN_PRESENTATION_FIGURE_SPACING},
                 {"liga", LITRYN_PRESENTATION_LIGATURES},
                 {"clig", LITRYN_PRESENTATION_LIGATURES},
                 {"dlig", LITRYN_PRESENTATION_DISCRETIONARY_LIGATURES},
                 {"kern", LITRYN_PRESENTATION_KERNING},
                 {"frac", LITRYN_PRESENTATION_FRACTIONS},
                 {"ordn", LITRYN_PRESENTATION_ORDINALS},
                 {"swsh", LITRYN_PRESENTATION_SWASH},
                 {"sups", LITRYN_PRESENTATION_FEATURES},
                 {"subs", LITRYN_PRESENTATION_FEATURES},
                 {"sinf", LITRYN_PRESENTATION_FEATURES}};

    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        if (!memcmp(tag, owned[i].tag, 4))
        {
            return owned[i].owner;
        }
    }
    /* ss01 to ss20. */
    const unsigned set = tag[0] == 's' && tag[1] == 's' && tag[2] >= '0' && tag[2] <= '9' &&
                                 tag[3] >= '0' && tag[3] <= '9'
                             ? (unsigned)(tag[2] - '0') * 10u + (unsigned)(tag[3] - '0')
                             : 0;
    return set >= 1 && set <= 20 ? LITRYN_PRESENTATION_STYLISTIC_SETS
                                 : LITRYN_PRESENTATION_PROPERTY_COUNT;
}

litryn_presentation_feature_outcome
litryn_presentation_feature(const unsigned char *bytes, size_t length,
                            unsigned char out[LITRYN_PRESENTATION_FEATURE_BYTES])
{
    const bool off = bytes && length && bytes[0] == '-';
    if (!bytes || length != 4u + off)
    {
        return LITRYN_PRESENTATION_FEATURE_INVALID;
    }
    for (size_t i = off; i < length; ++i)
    {
        if (bytes[i] <= 0x20 || bytes[i] >= 0x7F)
        {
            return LITRYN_PRESENTATION_FEATURE_INVALID;
        }
    }
    out[0] = off ? '-' : '+';
    memcpy(out + 1, bytes + off, 4);
    return litryn_presentation_feature_owner(out + 1) == LITRYN_PRESENTATION_PROPERTY_COUNT
               ? LITRYN_PRESENTATION_FEATURE_VALID
               : LITRYN_PRESENTATION_FEATURE_OWNED;
}

static int feature_order(const void *a, const void *c)
{
    return memcmp((const unsigned char *)a + 1, (const unsigned char *)c + 1, 4);
}

bool litryn_presentation_features_sort(unsigned char *entries, size_t count)
{
    if (count > 1)
    {
        qsort(entries, count, LITRYN_PRESENTATION_FEATURE_BYTES, feature_order);
    }
    for (size_t i = 1; i < count; ++i)
    {
        if (!feature_order(entries + (i - 1) * LITRYN_PRESENTATION_FEATURE_BYTES,
                           entries + i * LITRYN_PRESENTATION_FEATURE_BYTES))
        {
            return false;
        }
    }
    return true;
}

bool litryn_presentation_features_canonical(const unsigned char *bytes, size_t length)
{
    if (length % LITRYN_PRESENTATION_FEATURE_BYTES || (length && !bytes))
    {
        return false;
    }
    for (size_t at = 0; at < length; at += LITRYN_PRESENTATION_FEATURE_BYTES)
    {
        unsigned char entry[LITRYN_PRESENTATION_FEATURE_BYTES];
        const bool off = bytes[at] == '-';
        if ((!off && bytes[at] != '+') ||
            litryn_presentation_feature(bytes + at + !off, 4u + off, entry) !=
                LITRYN_PRESENTATION_FEATURE_VALID ||
            (at && feature_order(bytes + at - LITRYN_PRESENTATION_FEATURE_BYTES, bytes + at) >= 0))
        {
            return false;
        }
    }
    return true;
}

bool litryn_presentation_features_spelling(const unsigned char *text, size_t length,
                                           unsigned char *out, size_t *out_length, bool *owned)
{
    *out_length = 0;
    *owned = false;
    if (!text || length < 2 || text[0] != '[' || text[length - 1] != ']')
    {
        return false;
    }
    size_t count = 0;
    bool spoiled = false;
    for (size_t at = 1; at < length - 1;)
    {
        /* `"tag"` or `"-tag"`, then `, ` before another. */
        size_t end = at + 1;
        while (text[at] == '"' && end < length - 1 && text[end] != '"')
        {
            ++end;
        }
        if (text[at] != '"' || end >= length - 1)
        {
            return false;
        }
        const litryn_presentation_feature_outcome read = litryn_presentation_feature(
            text + at + 1, end - at - 1, out + count * LITRYN_PRESENTATION_FEATURE_BYTES);
        if (read == LITRYN_PRESENTATION_FEATURE_INVALID)
        {
            return false;
        }
        spoiled |= read == LITRYN_PRESENTATION_FEATURE_OWNED;
        ++count;
        at = end + 1;
        if (at < length - 1)
        {
            if (at + 2 >= length - 1 || text[at] != ',' || text[at + 1] != ' ')
            {
                return false;
            }
            at += 2;
        }
    }
    if (!litryn_presentation_features_sort(out, count))
    {
        return false;
    }
    *owned = spoiled;
    *out_length = spoiled ? 0 : count * LITRYN_PRESENTATION_FEATURE_BYTES;
    return !spoiled;
}
