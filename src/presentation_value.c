#include "presentation_value.h"
#include "utf8.h"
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
                                         "text-stroke"};
static const char *const paragraph_names[] = {
    "leading",  "space-before",     "space-after",    "break-before",     "keep-with-next",
    "orphans",  "widows",           "start-indent",   "tab-size",         "tab-stops",
    "drop-cap", "drop-cap-letters", "drop-cap-style", "first-indent",     "end-indent",
    "split",    "split-gutter",     "span",           "first-line-style", "baseline-grid-align",
    "marker",   "marker-gap"};
static const char *const composition_names[] = {"composer",       "objective",    "align",
                                                "hyphenate",      "word-spacing", "glyph-scaling",
                                                "letter-spacing", "protrusion",   "scoring"};
static const char *const counter_names[] = {"numbering", "mark-style", "reset-at"};
static const char *const box_names[] = {"fill", "stroke", "corner", "inset", "box-width"};
static const char *const object_names[] = {"columns",  "gutter",   "opacity", "blend",
                                           "shadow",   "glow",     "feather", "wrap",
                                           "wrap-gap", "wrap-side"};

litryn_presentation_property litryn_presentation_property_name(const unsigned char *bytes,
                                                               size_t length)
{
    /* Amendment 12: `font-weight` (400 or 700) and `italic` are the weight and style. */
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
        const char *words[3];
    } choices[] = {
        {LITRYN_PRESENTATION_CAPS, {"normal", "small", "all-small"}},
        {LITRYN_PRESENTATION_FIGURES, {"default", "lining", "oldstyle"}},
        {LITRYN_PRESENTATION_FIGURE_SPACING, {"default", "proportional", "tabular"}},
        {LITRYN_PRESENTATION_KERNING, {"metrics", "none", NULL}},
    };

    for (size_t i = 0; bytes && i < sizeof(choices) / sizeof(*choices); ++i)
    {
        for (unsigned k = 0; choices[i].property == property && k < 3 && choices[i].words[k]; ++k)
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
