/* Determinism: IEEE double addition, subtraction, multiplication and division are correctly
 * rounded on every target this builds for, and no libm function is called (the square root is
 * iterated here). Contracting a * b + c into a fused multiply-add would round differently, so it
 * is off: ISO C mode (C17, no extensions) already turns it off in GCC, and Clang follows this. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include "svg.h"

#include <string.h>

/* ---- Bounds --------------------------------------------------------------------------------- */

#define SVG_DEPTH 64u       /* XML elements inside one another. */
#define SVG_SCOPES 24u      /* Scopes a drawing opens inside one another. */
#define SVG_NAMESPACES 16u  /* Namespace declarations one element makes. */
#define SVG_REFERENCES 8u   /* Gradients referring to gradients. */
#define SVG_COORDINATE 1e6  /* Largest magnitude of a coordinate or length, in user units. */
#define SVG_VALUE 4096u     /* Longest attribute value decoded at once. */
#define SVG_ELEMENTS 16384u /* Elements in one file. */

static const char svg_namespace[] = "http://www.w3.org/2000/svg";
static const char xlink_namespace[] = "http://www.w3.org/1999/xlink";

typedef struct span
{
    size_t start, length;
} span;

typedef struct attribute
{
    span name, local, value;
    unsigned char space; /* 0 none (unprefixed), 1 xmlns declaration, 2 xlink, 3 xml, 4 other. */
} attribute;

typedef struct node
{
    span name, local;
    bool svg; /* In the SVG namespace. */
    size_t parent, first_child, next, attributes, attribute_count, offset;
} node;

typedef struct reader
{
    litryn_allocator allocator;
    const unsigned char *bytes;
    size_t count;
    size_t budget, live, peak;
    litryn_result result;
    litryn_svg_refusal why;
    size_t refused_at;
    node *nodes;
    size_t node_count, node_capacity;
    attribute *attributes;
    size_t attribute_count, attribute_capacity;
    litryn_svg_item *items;
    size_t item_count, item_capacity, item_limit;
    litryn_path_segment *segments;
    size_t segment_count, segment_capacity;
    unsigned scope_depth;
    char value[SVG_VALUE + 1]; /* One decoded attribute value. */
    char second[SVG_VALUE + 1];
} reader;

static bool refuse_at(reader *r, litryn_svg_refusal why, size_t at)
{
    if (r->result == LITRYN_OK)
    {
        r->why = why;
        r->refused_at = at;
        r->result = why == LITRYN_SVG_BOUND ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return false;
}

static bool grab(reader *r, size_t size, void **out)
{
    *out = NULL;
    if (!size)
    {
        return true;
    }
    if (size > r->budget - r->live)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, SIZE_MAX);
    }
    const litryn_result made = litryn_allocate(r->allocator, size, _Alignof(max_align_t), out);
    if (made != LITRYN_OK)
    {
        if (r->result == LITRYN_OK)
        {
            r->result = made;
        }
        return false;
    }
    r->live += size;
    r->peak = r->live > r->peak ? r->live : r->peak;
    return true;
}

static void drop(reader *r, void *memory, size_t size)
{
    if (memory && size)
    {
        litryn_deallocate(r->allocator, memory, size, _Alignof(max_align_t));
        r->live -= size;
    }
}

static bool grow(reader *r, void **buffer, size_t *capacity, size_t length, size_t element)
{
    if (length < *capacity)
    {
        return true;
    }
    if (*capacity > SIZE_MAX / 2 / element)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, SIZE_MAX);
    }
    const size_t next = *capacity ? *capacity * 2 : 16;
    void *moved;
    if (!grab(r, next * element, &moved))
    {
        return false;
    }
    if (length)
    {
        memcpy(moved, *buffer, length * element);
    }
    drop(r, *buffer, *capacity * element);
    *buffer = moved;
    *capacity = next;
    return true;
}

/* ---- XML ------------------------------------------------------------------------------------ */

static bool is_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool name_start(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80;
}

static bool name_char(unsigned char c)
{
    return name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

static bool span_is(const reader *r, span s, const char *word)
{
    const size_t n = strlen(word);
    return s.length == n && !memcmp(r->bytes + s.start, word, n);
}

static bool starts(const reader *r, size_t at, const char *word)
{
    const size_t n = strlen(word);
    return r->count - at >= n && !memcmp(r->bytes + at, word, n);
}

/* Every byte is UTF-8, no code point is a control character XML forbids. */
static bool valid_utf8(const unsigned char *b, size_t n)
{
    for (size_t k = 0; k < n;)
    {
        const unsigned char c = b[k];
        if (c < 0x80)
        {
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
            {
                return false;
            }
            ++k;
            continue;
        }
        size_t more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
        if (!more || c > 0xF4 || n - k <= more)
        {
            return false;
        }
        uint32_t cp = c & (0x3Fu >> more);
        for (size_t i = 1; i <= more; ++i)
        {
            if ((b[k + i] & 0xC0) != 0x80)
            {
                return false;
            }
            cp = cp << 6 | (b[k + i] & 0x3Fu);
        }
        if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF)
        {
            return false;
        }
        k += more + 1;
    }
    return true;
}

/* A reference `&…;` at `at` inside [at, end): one of the five predefined entities or a character
 * reference to a character XML admits. Its length, or 0 when it is none. */
static size_t reference(const reader *r, size_t at, size_t end, uint32_t *out)
{
    static const char *const names[5] = {"lt;", "gt;", "amp;", "quot;", "apos;"};
    static const char values[5] = {'<', '>', '&', '"', '\''};
    for (size_t k = 0; k < 5; ++k)
    {
        const size_t n = strlen(names[k]);
        if (end - at - 1 >= n && !memcmp(r->bytes + at + 1, names[k], n))
        {
            *out = (unsigned char)values[k];
            return n + 1;
        }
    }
    size_t k = at + 1;
    if (k >= end || r->bytes[k] != '#')
    {
        return 0;
    }
    ++k;
    const bool hex = k < end && r->bytes[k] == 'x';
    k += hex;
    uint32_t v = 0;
    size_t digits = 0;
    for (; k < end && r->bytes[k] != ';'; ++k, ++digits)
    {
        const unsigned char c = r->bytes[k];
        const int d = c >= '0' && c <= '9'          ? c - '0'
                      : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                    : -1;
        if (d < 0 || digits > 8)
        {
            return 0;
        }
        v = v * (hex ? 16u : 10u) + (uint32_t)d;
    }
    if (k >= end || !digits || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF) || v == 0xFFFE ||
        v == 0xFFFF || (v < 0x20 && v != 9 && v != 10 && v != 13))
    {
        return 0;
    }
    *out = v;
    return k + 1 - at;
}

/* Character data or an attribute value [at, end): no `<`, each `&` a reference. */
static bool character_data(reader *r, size_t at, size_t end, bool value)
{
    for (size_t k = at; k < end; ++k)
    {
        const unsigned char c = r->bytes[k];
        if (c == '<' && value)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, k);
        }
        if (c == '&')
        {
            uint32_t cp;
            const size_t n = reference(r, k, end, &cp);
            if (!n)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, k);
            }
            k += n - 1;
        }
    }
    return true;
}

static void skip_space(const reader *r, size_t *at)
{
    while (*at < r->count && is_space(r->bytes[*at]))
    {
        ++*at;
    }
}

static span read_name(const reader *r, size_t *at)
{
    span s = {*at, 0};
    if (*at < r->count && name_start(r->bytes[*at]))
    {
        while (*at < r->count && name_char(r->bytes[*at]))
        {
            ++*at;
        }
    }
    s.length = *at - s.start;
    return s;
}

/* The part of a name after its prefix. */
static span local_of(const reader *r, span name, span *prefix)
{
    for (size_t k = 0; k < name.length; ++k)
    {
        if (r->bytes[name.start + k] == ':')
        {
            *prefix = (span){name.start, k};
            return (span){name.start + k + 1, name.length - k - 1};
        }
    }
    *prefix = (span){name.start, 0};
    return name;
}

/* Comments, processing instructions (a style sheet refuses, the declaration is checked) and
 * whitespace between markup at the document's level. */
static bool misc(reader *r, size_t *at, bool prolog)
{
    for (;;)
    {
        skip_space(r, at);
        if (starts(r, *at, "<!--"))
        {
            const size_t open = *at;
            size_t k = *at + 4;
            while (k + 3 <= r->count && memcmp(r->bytes + k, "-->", 3))
            {
                ++k;
            }
            if (k + 3 > r->count)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, open);
            }
            *at = k + 3;
        }
        else if (starts(r, *at, "<?"))
        {
            const size_t open = *at;
            size_t k = *at + 2;
            const span target = read_name(r, &k);
            size_t end = k;
            while (end + 2 <= r->count && memcmp(r->bytes + end, "?>", 2))
            {
                ++end;
            }
            if (!target.length || end + 2 > r->count)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, open);
            }
            if (span_is(r, target, "xml-stylesheet"))
            {
                return refuse_at(r, LITRYN_SVG_STYLE, open);
            }
            if (target.length == 3 && (r->bytes[target.start] | 32) == 'x' &&
                (r->bytes[target.start + 1] | 32) == 'm' &&
                (r->bytes[target.start + 2] | 32) == 'l')
            {
                /* The declaration, first or nowhere: UTF-8 if it names an encoding. */
                if (!prolog || open != 0 || !span_is(r, target, "xml"))
                {
                    if (!(prolog && open == 3 && span_is(r, target, "xml")))
                    {
                        return refuse_at(r, LITRYN_SVG_MALFORMED, open);
                    }
                }
                for (size_t e = k; e + 8 <= end; ++e)
                {
                    if (!memcmp(r->bytes + e, "encoding", 8))
                    {
                        size_t v = e + 8;
                        while (v < end && (is_space(r->bytes[v]) || r->bytes[v] == '='))
                        {
                            ++v;
                        }
                        const unsigned char q = v < end ? r->bytes[v] : 0;
                        static const char utf8[] = "utf-8";
                        bool same = (q == '"' || q == '\'') && end - v >= 7;
                        for (size_t i = 0; same && i < 5; ++i)
                        {
                            same = (r->bytes[v + 1 + i] | 32) == (unsigned char)utf8[i] ||
                                   (i == 3 && r->bytes[v + 1 + i] == '-');
                        }
                        if (!same || r->bytes[v + 6] != q)
                        {
                            return refuse_at(r, LITRYN_SVG_MALFORMED, open);
                        }
                    }
                }
            }
            *at = end + 2;
        }
        else if (starts(r, *at, "<!DOCTYPE") || starts(r, *at, "<!"))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, *at); /* No DTD. */
        }
        else
        {
            return true;
        }
        prolog = false;
    }
}

static bool add_node(reader *r, node n, size_t *index)
{
    if (r->node_count == SVG_ELEMENTS)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, n.offset);
    }
    if (!grow(r, (void **)&r->nodes, &r->node_capacity, r->node_count, sizeof(node)))
    {
        return false;
    }
    *index = r->node_count;
    r->nodes[r->node_count++] = n;
    return true;
}

/* The element at *at, its attributes, and everything inside it. */
static bool element(reader *r, size_t *at, size_t parent, unsigned depth, size_t *out)
{
    const size_t open = *at;
    if (depth >= SVG_DEPTH)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, open);
    }
    ++*at;
    node n = {.parent = parent,
              .first_child = SIZE_MAX,
              .next = SIZE_MAX,
              .attributes = r->attribute_count,
              .offset = open};
    n.name = read_name(r, at);
    if (!n.name.length)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, open);
    }
    for (;;)
    {
        const size_t before = *at;
        skip_space(r, at);
        if (*at >= r->count)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, open);
        }
        if (r->bytes[*at] == '>' || r->bytes[*at] == '/')
        {
            break;
        }
        if (*at == before)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, *at);
        }
        attribute a = {0};
        a.name = read_name(r, at);
        skip_space(r, at);
        if (!a.name.length || *at >= r->count || r->bytes[*at] != '=')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, a.name.start);
        }
        ++*at;
        skip_space(r, at);
        const unsigned char q = *at < r->count ? r->bytes[*at] : 0;
        if (q != '"' && q != '\'')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, a.name.start);
        }
        const size_t start = ++*at;
        while (*at < r->count && r->bytes[*at] != q)
        {
            ++*at;
        }
        if (*at >= r->count)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, a.name.start);
        }
        a.value = (span){start, *at - start};
        ++*at;
        if (!character_data(r, a.value.start, a.value.start + a.value.length, true))
        {
            return false;
        }
        for (size_t k = n.attributes; k < r->attribute_count; ++k)
        {
            const span other = r->attributes[k].name;
            if (other.length == a.name.length &&
                !memcmp(r->bytes + other.start, r->bytes + a.name.start, a.name.length))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, a.name.start);
            }
        }
        if (!grow(r, (void **)&r->attributes, &r->attribute_capacity, r->attribute_count,
                  sizeof(attribute)))
        {
            return false;
        }
        r->attributes[r->attribute_count++] = a;
        ++n.attribute_count;
    }
    size_t index;
    if (!add_node(r, n, &index))
    {
        return false;
    }
    *out = index;
    if (r->bytes[*at] == '/')
    {
        if (*at + 1 >= r->count || r->bytes[*at + 1] != '>')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, *at);
        }
        *at += 2;
        return true;
    }
    ++*at;
    size_t last = SIZE_MAX;
    for (;;)
    {
        const size_t text = *at;
        while (*at < r->count && r->bytes[*at] != '<')
        {
            ++*at;
        }
        if (!character_data(r, text, *at, false))
        {
            return false;
        }
        if (*at >= r->count)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, open);
        }
        if (starts(r, *at, "</"))
        {
            *at += 2;
            const span closing = read_name(r, at);
            skip_space(r, at);
            const span name = r->nodes[index].name;
            if (closing.length != name.length ||
                memcmp(r->bytes + closing.start, r->bytes + name.start, name.length) ||
                *at >= r->count || r->bytes[*at] != '>')
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, closing.start);
            }
            ++*at;
            return true;
        }
        if (starts(r, *at, "<!--") || starts(r, *at, "<?"))
        {
            if (!misc(r, at, false))
            {
                return false;
            }
            continue;
        }
        if (starts(r, *at, "<![CDATA["))
        {
            const size_t cdata = *at;
            size_t k = *at + 9;
            while (k + 3 <= r->count && memcmp(r->bytes + k, "]]>", 3))
            {
                ++k;
            }
            if (k + 3 > r->count)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, cdata);
            }
            *at = k + 3;
            continue;
        }
        if (starts(r, *at, "<!"))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, *at);
        }
        size_t child;
        if (!element(r, at, index, depth + 1, &child))
        {
            return false;
        }
        if (last == SIZE_MAX)
        {
            r->nodes[index].first_child = child;
        }
        else
        {
            r->nodes[last].next = child;
        }
        last = child;
    }
}

/* The namespace `prefix` is bound to at node `at` (the default one for an empty prefix): 0 none,
 * 1 SVG, 2 XLink, 3 XML, 4 another. */
static unsigned bound_namespace(const reader *r, size_t at, span prefix)
{
    if (prefix.length == 3 && !memcmp(r->bytes + prefix.start, "xml", 3))
    {
        return 3;
    }
    for (size_t n = at; n != SIZE_MAX; n = r->nodes[n].parent)
    {
        const node *e = &r->nodes[n];
        for (size_t k = 0; k < e->attribute_count; ++k)
        {
            const attribute *a = &r->attributes[e->attributes + k];
            const span name = a->name;
            const bool declares =
                prefix.length
                    ? name.length == 6 + prefix.length &&
                          !memcmp(r->bytes + name.start, "xmlns:", 6) &&
                          !memcmp(r->bytes + name.start + 6, r->bytes + prefix.start, prefix.length)
                    : span_is(r, name, "xmlns");
            if (!declares)
            {
                continue;
            }
            const span v = a->value;
            if (v.length == strlen(svg_namespace) &&
                !memcmp(r->bytes + v.start, svg_namespace, v.length))
            {
                return 1;
            }
            if (v.length == strlen(xlink_namespace) &&
                !memcmp(r->bytes + v.start, xlink_namespace, v.length))
            {
                return 2;
            }
            return v.length ? 4 : 0;
        }
    }
    return 0;
}

static bool namespaces(reader *r)
{
    for (size_t i = 0; i < r->node_count; ++i)
    {
        node *n = &r->nodes[i];
        span prefix;
        n->local = local_of(r, n->name, &prefix);
        n->svg = bound_namespace(r, i, prefix) == 1;
        unsigned declarations = 0;
        for (size_t k = 0; k < n->attribute_count; ++k)
        {
            attribute *a = &r->attributes[n->attributes + k];
            span p;
            a->local = local_of(r, a->name, &p);
            if (span_is(r, a->name, "xmlns") ||
                (p.length == 5 && !memcmp(r->bytes + p.start, "xmlns", 5)))
            {
                a->space = 1;
                if (++declarations > SVG_NAMESPACES)
                {
                    return refuse_at(r, LITRYN_SVG_BOUND, a->name.start);
                }
            }
            else
            {
                a->space = p.length ? (unsigned char)(bound_namespace(r, i, p) == 2   ? 2
                                                      : bound_namespace(r, i, p) == 3 ? 3
                                                                                      : 4)
                                    : 0;
            }
        }
    }
    return true;
}

/* An attribute's value decoded into `out`: references replaced, whitespace as spaces. */
static bool decode(reader *r, const attribute *a, char *out)
{
    size_t n = 0;
    for (size_t k = a->value.start; k < a->value.start + a->value.length; ++k)
    {
        unsigned char c = r->bytes[k];
        uint32_t cp = c;
        if (c == '&')
        {
            k += reference(r, k, a->value.start + a->value.length, &cp) - 1;
        }
        unsigned char encoded[4];
        size_t length = 1;
        if (cp < 0x80)
        {
            encoded[0] = is_space((unsigned char)cp) ? ' ' : (unsigned char)cp;
        }
        else if (c == '&')
        {
            length = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            for (size_t i = length; i-- > 1;)
            {
                encoded[i] = (unsigned char)(0x80 | (cp & 0x3F));
                cp >>= 6;
            }
            encoded[0] = (unsigned char)((length == 2 ? 0xC0 : length == 3 ? 0xE0 : 0xF0) | cp);
        }
        else
        {
            encoded[0] = c;
        }
        if (n + length > SVG_VALUE)
        {
            return refuse_at(r, LITRYN_SVG_BOUND, a->name.start);
        }
        memcpy(out + n, encoded, length);
        n += length;
    }
    out[n] = 0;
    return true;
}

/* The unprefixed attribute `name` of node `at`, or NULL. */
static const attribute *find(const reader *r, size_t at, const char *name)
{
    const node *n = &r->nodes[at];
    for (size_t k = 0; k < n->attribute_count; ++k)
    {
        const attribute *a = &r->attributes[n->attributes + k];
        if (a->space == 0 && span_is(r, a->name, name))
        {
            return a;
        }
    }
    return NULL;
}

/* An element's `href`, plain or XLink's. */
static const attribute *href_of(const reader *r, size_t at)
{
    const node *n = &r->nodes[at];
    for (size_t k = 0; k < n->attribute_count; ++k)
    {
        const attribute *a = &r->attributes[n->attributes + k];
        if ((a->space == 0 || a->space == 2) && span_is(r, a->local, "href"))
        {
            return a;
        }
    }
    return NULL;
}

/* ---- Numbers -------------------------------------------------------------------------------- */

static double square_root(double v)
{
    if (!(v > 0))
    {
        return 0;
    }
    /* A power of two near the root, then Newton's steps to convergence: the same steps
     * everywhere. */
    double x = 1;
    double scaled = v;
    while (scaled > 4)
    {
        scaled /= 4;
        x *= 2;
    }
    while (scaled < 0.25)
    {
        scaled *= 4;
        x /= 2;
    }
    for (int k = 0; k < 64; ++k)
    {
        const double next = (x + v / x) / 2;
        if (next == x)
        {
            break;
        }
        x = next;
    }
    return x;
}

static double magnitude(double v)
{
    return v < 0 ? -v : v;
}

static void skip_separators(const char **s, bool comma)
{
    while (**s == ' ')
    {
        ++*s;
    }
    if (comma && **s == ',')
    {
        ++*s;
        while (**s == ' ')
        {
            ++*s;
        }
    }
}

/* A number at *s (SVG's: sign, digits, a point, an exponent), exactly as a decimal mantissa and
 * power of ten when it is one of at most 18 digits, and as a double. */
typedef struct decimal
{
    double value;
    uint64_t mantissa;
    int exponent; /* value = mantissa * 10^exponent, sign apart, when exact. */
    bool negative, exact;
} decimal;

static bool number(const char **s, decimal *out)
{
    const char *p = *s;
    *out = (decimal){.exact = true};
    if (*p == '+' || *p == '-')
    {
        out->negative = *p == '-';
        ++p;
    }
    bool digits = false;
    bool point = false;
    int scale = 0;
    for (;; ++p)
    {
        if (*p >= '0' && *p <= '9')
        {
            digits = true;
            if (out->mantissa > (UINT64_MAX - 9) / 10 ||
                out->mantissa >= UINT64_C(100000000000000000))
            {
                out->exact = false;
                if (!point)
                {
                    ++scale;
                }
                continue;
            }
            out->mantissa = out->mantissa * 10 + (uint64_t)(*p - '0');
            scale -= point;
        }
        else if (*p == '.' && !point)
        {
            point = true;
        }
        else
        {
            break;
        }
    }
    if (!digits)
    {
        return false;
    }
    if ((*p == 'e' || *p == 'E') && (p[1] == '+' || p[1] == '-' || (p[1] >= '0' && p[1] <= '9')))
    {
        ++p;
        const bool minus = *p == '-';
        p += *p == '+' || *p == '-';
        int e = 0;
        if (!(*p >= '0' && *p <= '9'))
        {
            return false;
        }
        for (; *p >= '0' && *p <= '9'; ++p)
        {
            e = e < 1000 ? e * 10 + (*p - '0') : e;
        }
        scale += minus ? -e : e;
    }
    out->exponent = scale;
    /* The value: the mantissa scaled by powers of ten, each step correctly rounded. */
    double v = (double)out->mantissa;
    if (scale > 400 || scale < -400)
    {
        v = scale > 0 && out->mantissa ? 1e300 : 0;
    }
    else
    {
        for (int k = 0; k < scale; ++k)
        {
            v *= 10;
        }
        for (int k = 0; k > scale; --k)
        {
            v /= 10;
        }
    }
    out->value = out->negative ? -v : v;
    *s = p;
    return true;
}

/* A length or coordinate: a number with an absolute unit or none, in user units (px). */
static bool length_of(reader *r, const char **s, double *out, size_t at)
{
    decimal d;
    if (!number(s, &d))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }

    static const struct
    {
        const char *unit;
        double per;
    } units[] = {{"px", 1},  {"pt", 96.0 / 72}, {"pc", 16},
                 {"in", 96}, {"cm", 96 / 2.54}, {"mm", 96 / 25.4}};

    double v = d.value;
    if (**s == '%' || ((**s == 'e') && ((*s)[1] == 'm' || (*s)[1] == 'x')))
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
    }
    for (size_t k = 0; k < sizeof(units) / sizeof(units[0]); ++k)
    {
        if (!strncmp(*s, units[k].unit, 2))
        {
            v *= units[k].per;
            *s += 2;
            break;
        }
    }
    if (magnitude(v) > SVG_COORDINATE)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, at);
    }
    *out = v;
    return true;
}

/* A whole value that is one length. */
static bool length_value(reader *r, const char *s, double *out, size_t at)
{
    skip_separators(&s, false);
    if (!length_of(r, &s, out, at))
    {
        return false;
    }
    skip_separators(&s, false);
    return !*s || refuse_at(r, LITRYN_SVG_MALFORMED, at);
}

static bool fixed(reader *r, double v, int64_t *out, size_t at)
{
    if (!(magnitude(v) <= 2147483647.0))
    {
        return refuse_at(r, LITRYN_SVG_BOUND, at);
    }
    /* Q31.32, rounded to nearest, ties away from zero, by exact scaling and truncation. */
    const double scaled = v * 4294967296.0;
    const double rounded = scaled < 0 ? scaled - 0.5 : scaled + 0.5;
    *out = (int64_t)rounded;
    return true;
}

/* ---- Transforms ----------------------------------------------------------------------------- */

typedef struct matrix
{
    double a, b, c, d, e, f;
} matrix;

static const matrix identity = {1, 0, 0, 1, 0, 0};

static matrix multiply(matrix m, matrix n)
{
    /* m after n: m * n. */
    return (matrix){m.a * n.a + m.c * n.b,       m.b * n.a + m.d * n.b,
                    m.a * n.c + m.c * n.d,       m.b * n.c + m.d * n.d,
                    m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

static void apply(matrix m, double x, double y, double *ox, double *oy)
{
    *ox = m.a * x + m.c * y + m.e;
    *oy = m.b * x + m.d * y + m.f;
}

static bool is_identity(matrix m)
{
    return m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.e == 0 && m.f == 0;
}

/* Sine and cosine of `degrees`, written as a decimal, through core's exact series. */
static bool turn(reader *r, decimal degrees, double *sine, double *cosine, size_t at)
{
    if (!degrees.exact || degrees.exponent > 0 || degrees.exponent < -18)
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
    }
    uint64_t denominator = 1;
    for (int k = 0; k > degrees.exponent; --k)
    {
        denominator *= 10;
    }
    int64_t s;
    int64_t c;
    if (litryn_affine_sincos(degrees.mantissa, denominator, degrees.negative, &s, &c) != LITRYN_OK)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, at);
    }
    *sine = (double)s / 4294967296.0;
    *cosine = (double)c / 4294967296.0;
    return true;
}

/* A transform list: matrix, translate, scale, rotate (about a point), skewX, skewY. */
static bool transform_list(reader *r, const char *s, matrix *out, size_t at)
{
    *out = identity;
    skip_separators(&s, false);
    while (*s)
    {
        static const char *const kinds[6] = {"matrix", "translate", "scale",
                                             "rotate", "skewX",     "skewY"};
        static const unsigned least[6] = {6, 1, 1, 1, 1, 1};
        static const unsigned most[6] = {6, 2, 2, 3, 1, 1};
        size_t kind = 6;
        for (size_t k = 0; k < 6; ++k)
        {
            if (!strncmp(s, kinds[k], strlen(kinds[k])))
            {
                kind = k;
                s += strlen(kinds[k]);
                break;
            }
        }
        skip_separators(&s, false);
        if (kind == 6 || *s != '(')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        ++s;
        decimal v[6];
        unsigned n = 0;
        skip_separators(&s, false);
        while (*s != ')')
        {
            if (n == 6 || !number(&s, &v[n]))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            ++n;
            skip_separators(&s, true);
        }
        ++s;
        if (n < least[kind] || n > most[kind] || (kind == 3 && n == 2))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        matrix m = identity;
        double sine;
        double cosine;
        switch (kind)
        {
            case 0:
                m = (matrix){v[0].value, v[1].value, v[2].value,
                             v[3].value, v[4].value, v[5].value};
                break;
            case 1:
                m.e = v[0].value;
                m.f = n > 1 ? v[1].value : 0;
                break;
            case 2:
                m.a = v[0].value;
                m.d = n > 1 ? v[1].value : v[0].value;
                break;
            case 3:
                if (!turn(r, v[0], &sine, &cosine, at))
                {
                    return false;
                }
                m = (matrix){cosine, sine, -sine, cosine, 0, 0};
                if (n == 3)
                {
                    const matrix to = {1, 0, 0, 1, v[1].value, v[2].value};
                    const matrix back = {1, 0, 0, 1, -v[1].value, -v[2].value};
                    m = multiply(to, multiply(m, back));
                }
                break;
            default:
                if (!turn(r, v[0], &sine, &cosine, at))
                {
                    return false;
                }
                if (cosine == 0)
                {
                    return refuse_at(r, LITRYN_SVG_MALFORMED, at);
                }
                if (kind == 4)
                {
                    m.c = sine / cosine;
                }
                else
                {
                    m.b = sine / cosine;
                }
                break;
        }
        for (unsigned k = 0; k < n; ++k)
        {
            if (magnitude(v[k].value) > SVG_COORDINATE)
            {
                return refuse_at(r, LITRYN_SVG_BOUND, at);
            }
        }
        *out = multiply(*out, m);
        skip_separators(&s, true);
    }
    return true;
}

/* ---- Outlines ------------------------------------------------------------------------------- */

/* An outline in doubles, before it is rounded into the drawing's segments. */
typedef struct outline
{
    litryn_path_segment *s; /* Rounded, appended to the reader's segments. */
    size_t first;
    double x, y;             /* The current point. */
    double start_x, start_y; /* The subpath's start. */
    bool open;               /* A subpath has begun. */
    matrix fold;             /* Applied to every point (a clip's child transform). */
    double box[4];           /* Exact bounds of what was drawn. */
    bool boxed;
} outline;

static void bound(outline *o, double x, double y)
{
    if (!o->boxed)
    {
        o->box[0] = o->box[2] = x;
        o->box[1] = o->box[3] = y;
        o->boxed = true;
        return;
    }
    o->box[0] = x < o->box[0] ? x : o->box[0];
    o->box[1] = y < o->box[1] ? y : o->box[1];
    o->box[2] = x > o->box[2] ? x : o->box[2];
    o->box[3] = y > o->box[3] ? y : o->box[3];
}

static bool emit(reader *r, outline *o, litryn_path_verb verb, const double *xs, const double *ys,
                 unsigned points, size_t at)
{
    if (!grow(r, (void **)&r->segments, &r->segment_capacity, r->segment_count,
              sizeof(litryn_path_segment)))
    {
        return false;
    }
    litryn_path_segment s = {.verb = verb};
    for (unsigned k = 0; k < points; ++k)
    {
        double x;
        double y;
        apply(o->fold, xs[k], ys[k], &x, &y);
        if (magnitude(x) > SVG_COORDINATE || magnitude(y) > SVG_COORDINATE)
        {
            return refuse_at(r, LITRYN_SVG_BOUND, at);
        }
        if (!fixed(r, x, &s.x[k], at) || !fixed(r, y, &s.y[k], at))
        {
            return false;
        }
    }
    r->segments[r->segment_count++] = s;
    return true;
}

static bool move_to(reader *r, outline *o, double x, double y, size_t at)
{
    o->x = o->start_x = x;
    o->y = o->start_y = y;
    o->open = true;
    return emit(r, o, LITRYN_PATH_MOVE, &x, &y, 1, at);
}

static bool line_to(reader *r, outline *o, double x, double y, size_t at)
{
    bound(o, o->x, o->y);
    bound(o, x, y);
    o->x = x;
    o->y = y;
    return emit(r, o, LITRYN_PATH_LINE, &x, &y, 1, at);
}

/* Extremes of one coordinate of a Bezier curve of `degree` 2 or 3 with points p, where its
 * derivative vanishes. */
static void curve_extremes(outline *o, const double *px, const double *py, unsigned degree)
{
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        const double *p = axis ? py : px;
        double roots[2];
        unsigned n = 0;
        if (degree == 2)
        {
            const double den = p[0] - 2 * p[1] + p[2];
            if (den != 0)
            {
                roots[n++] = (p[0] - p[1]) / den;
            }
        }
        else
        {
            /* Derivative: 3((p1-p0)(1-t)^2 + 2(p2-p1)t(1-t) + (p3-p2)t^2): a t^2 + b t + c. */
            const double a = -p[0] + 3 * p[1] - 3 * p[2] + p[3];
            const double b = 2 * (p[0] - 2 * p[1] + p[2]);
            const double c = p[1] - p[0];
            if (a == 0)
            {
                if (b != 0)
                {
                    roots[n++] = -c / b;
                }
            }
            else
            {
                const double disc = b * b - 4 * a * c;
                if (disc >= 0)
                {
                    const double q = square_root(disc);
                    roots[n++] = (-b + q) / (2 * a);
                    roots[n++] = (-b - q) / (2 * a);
                }
            }
        }
        for (unsigned k = 0; k < n; ++k)
        {
            const double t = roots[k];
            if (!(t > 0 && t < 1))
            {
                continue;
            }
            const double u = 1 - t;
            double x;
            double y;
            if (degree == 2)
            {
                x = u * u * px[0] + 2 * u * t * px[1] + t * t * px[2];
                y = u * u * py[0] + 2 * u * t * py[1] + t * t * py[2];
            }
            else
            {
                x = u * u * u * px[0] + 3 * u * u * t * px[1] + 3 * u * t * t * px[2] +
                    t * t * t * px[3];
                y = u * u * u * py[0] + 3 * u * u * t * py[1] + 3 * u * t * t * py[2] +
                    t * t * t * py[3];
            }
            bound(o, x, y);
        }
    }
}

static bool curve_to(reader *r, outline *o, const double *xs, const double *ys, unsigned degree,
                     size_t at)
{
    const double px[4] = {o->x, xs[0], xs[1], degree == 3 ? xs[2] : 0};
    const double py[4] = {o->y, ys[0], ys[1], degree == 3 ? ys[2] : 0};
    bound(o, px[0], py[0]);
    bound(o, px[degree], py[degree]);
    curve_extremes(o, px, py, degree);
    o->x = px[degree];
    o->y = py[degree];
    return emit(r, o, degree == 3 ? LITRYN_PATH_CUBIC : LITRYN_PATH_QUAD, xs, ys, degree, at);
}

static bool close_path(reader *r, outline *o, size_t at)
{
    o->x = o->start_x;
    o->y = o->start_y;
    return emit(r, o, LITRYN_PATH_CLOSE, NULL, NULL, 0, at);
}

/* One piece of an arc of at most 90 degrees between unit vectors (ux, uy) and (vx, vy) on the
 * ellipse mapped by e, as one cubic. */
static bool arc_piece(reader *r, outline *o, matrix e, double ux, double uy, double vx, double vy,
                      bool positive, size_t at)
{
    const double cross = ux * vy - uy * vx;
    const double dot = ux * vx + uy * vy;
    /* tan(phi / 2) from the half-angle identity, then tan(phi / 4); 4/3 of it is the handle. */
    const double half = magnitude(cross) / (1 + dot);
    const double quarter = half / (1 + square_root(1 + half * half));
    const double k = 4.0 / 3.0 * quarter;
    const double s = positive ? 1 : -1;
    const double pts[3][2] = {
        {ux - s * k * uy, uy + s * k * ux}, {vx + s * k * vy, vy - s * k * vx}, {vx, vy}};
    double xs[3];
    double ys[3];
    for (size_t i = 0; i < 3; ++i)
    {
        apply(e, pts[i][0], pts[i][1], &xs[i], &ys[i]);
    }
    return curve_to(r, o, xs, ys, 3, at);
}

static void normalize(double *x, double *y)
{
    const double n = square_root(*x * *x + *y * *y);
    if (n > 0)
    {
        *x /= n;
        *y /= n;
    }
}

/* An arc between unit vectors u and v, turning positive (y down: clockwise on the page) or not,
 * split by bisection into pieces of at most 90 degrees. */
static bool arc_split(reader *r, outline *o, matrix e, double ux, double uy, double vx, double vy,
                      bool positive, unsigned depth, size_t at)
{
    const double cross = ux * vy - uy * vx;
    const double dot = ux * vx + uy * vy;
    const bool turning = positive ? cross > 0 : cross < 0;
    /* Within 90 degrees in the right direction: one piece. */
    if (depth >= 3 || (dot >= 0 && (turning || cross == 0) && !(cross == 0 && dot < 0)))
    {
        if (cross == 0 && dot > 0 && depth == 0)
        {
            /* A whole turn from u to itself cannot be: an arc is never empty here. */
        }
        return arc_piece(r, o, e, ux, uy, vx, vy, positive, at);
    }
    double mx = ux + vx;
    double my = uy + vy;
    if (magnitude(mx) < 1e-12 && magnitude(my) < 1e-12)
    {
        /* Opposite: the midpoint is u turned a quarter in the arc's direction. */
        mx = positive ? -uy : uy;
        my = positive ? ux : -ux;
    }
    else if (!turning)
    {
        /* The long way round: the midpoint is opposite the short one. */
        mx = -mx;
        my = -my;
    }
    normalize(&mx, &my);
    return arc_split(r, o, e, ux, uy, mx, my, positive, depth + 1, at) &&
           arc_split(r, o, e, mx, my, vx, vy, positive, depth + 1, at);
}

/* SVG's elliptical arc from the current point (its implementation notes, F.6.5 and F.6.6). */
static bool arc_to(reader *r, outline *o, double rx, double ry, decimal rotation, bool large,
                   bool sweep, double x, double y, size_t at)
{
    const double x1 = o->x;
    const double y1 = o->y;
    if (x1 == x && y1 == y)
    {
        return true;
    }
    rx = magnitude(rx);
    ry = magnitude(ry);
    if (rx == 0 || ry == 0)
    {
        return line_to(r, o, x, y, at);
    }
    double sine;
    double cosine;
    if (!turn(r, rotation, &sine, &cosine, at))
    {
        return false;
    }
    const double dx = (x1 - x) / 2;
    const double dy = (y1 - y) / 2;
    const double px = cosine * dx + sine * dy;
    const double py = -sine * dx + cosine * dy;
    const double lambda = (px * px) / (rx * rx) + (py * py) / (ry * ry);
    if (lambda > 1)
    {
        const double grow_by = square_root(lambda);
        rx *= grow_by;
        ry *= grow_by;
    }
    const double num = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px;
    const double den = rx * rx * py * py + ry * ry * px * px;
    double coefficient = den > 0 && num > 0 ? square_root(num / den) : 0;
    if (large == sweep)
    {
        coefficient = -coefficient;
    }
    const double cxp = coefficient * rx * py / ry;
    const double cyp = -coefficient * ry * px / rx;
    const double cx = cosine * cxp - sine * cyp + (x1 + x) / 2;
    const double cy = sine * cxp + cosine * cyp + (y1 + y) / 2;
    double ux = (px - cxp) / rx;
    double uy = (py - cyp) / ry;
    double vx = (-px - cxp) / rx;
    double vy = (-py - cyp) / ry;
    normalize(&ux, &uy);
    normalize(&vx, &vy);
    /* The unit circle mapped onto the ellipse: scale, rotate, move to the centre. */
    const matrix e = {cosine * rx, sine * rx, -sine * ry, cosine * ry, cx, cy};
    /* sweep 1 is positive-angle in SVG's y-down coordinates. */
    if (!arc_split(r, o, e, ux, uy, vx, vy, sweep, 0, at))
    {
        return false;
    }
    /* End exactly where the arc was asked to. */
    o->x = x;
    o->y = y;
    double ex;
    double ey;
    apply(o->fold, x, y, &ex, &ey);
    litryn_path_segment *last = &r->segments[r->segment_count - 1];
    return fixed(r, ex, &last->x[2], at) && fixed(r, ey, &last->y[2], at);
}

/* A path's `d`. */
static bool path_data(reader *r, outline *o, const char *s, size_t at)
{
    char command = 0;
    double last_cx = 0;
    double last_cy = 0;
    char last = 0;
    skip_separators(&s, false);
    if (*s && *s != 'M' && *s != 'm')
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    while (*s)
    {
        if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z'))
        {
            if (!strchr("MmLlHhVvCcSsQqTtAaZz", *s))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            command = *s++;
            skip_separators(&s, false);
            if (command == 'Z' || command == 'z')
            {
                if (!o->open || !close_path(r, o, at))
                {
                    return r->result != LITRYN_OK ? false : refuse_at(r, LITRYN_SVG_MALFORMED, at);
                }
                last = 'Z';
                skip_separators(&s, true);
                continue;
            }
        }
        else if (!command || command == 'Z' || command == 'z')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        const bool relative = command >= 'a';
        const char upper = (char)(relative ? command - 32 : command);
        static const char *const counts = "M2L2H1V1C6S4Q4T2A7";
        unsigned n = (unsigned)(strchr(counts, upper)[1] - '0');
        double v[7];
        decimal rotation = {0};
        bool flags[2] = {false, false};
        for (unsigned k = 0; k < n; ++k)
        {
            if (upper == 'A' && (k == 3 || k == 4))
            {
                /* Flags are one digit, separated or not. */
                if (*s != '0' && *s != '1')
                {
                    return refuse_at(r, LITRYN_SVG_MALFORMED, at);
                }
                flags[k - 3] = *s == '1';
                ++s;
                skip_separators(&s, true);
                continue;
            }
            decimal d;
            if (!number(&s, &d))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            if (magnitude(d.value) > SVG_COORDINATE)
            {
                return refuse_at(r, LITRYN_SVG_BOUND, at);
            }
            if (upper == 'A' && k == 2)
            {
                rotation = d;
            }
            v[k] = d.value;
            skip_separators(&s, true);
        }
        if (!o->open && upper != 'M')
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        const double ox = relative ? o->x : 0;
        const double oy = relative ? o->y : 0;
        bool ok = true;
        double xs[3];
        double ys[3];
        switch (upper)
        {
            case 'M':
                ok = move_to(r, o, v[0] + ox, v[1] + oy, at);
                command = relative ? 'l' : 'L'; /* Further pairs draw lines. */
                break;
            case 'L':
                ok = line_to(r, o, v[0] + ox, v[1] + oy, at);
                break;
            case 'H':
                ok = line_to(r, o, v[0] + ox, o->y, at);
                break;
            case 'V':
                ok = line_to(r, o, o->x, v[0] + oy, at);
                break;
            case 'C':
            case 'S':
            {
                unsigned k = 0;
                if (upper == 'S')
                {
                    const bool after = last == 'C' || last == 'S';
                    xs[0] = after ? 2 * o->x - last_cx : o->x;
                    ys[0] = after ? 2 * o->y - last_cy : o->y;
                    k = 1;
                }
                for (unsigned i = 0; k < 3; ++k, ++i)
                {
                    xs[k] = v[2 * i] + ox;
                    ys[k] = v[2 * i + 1] + oy;
                }
                last_cx = xs[1];
                last_cy = ys[1];
                ok = curve_to(r, o, xs, ys, 3, at);
                break;
            }
            case 'Q':
            case 'T':
            {
                if (upper == 'T')
                {
                    const bool after = last == 'Q' || last == 'T';
                    xs[0] = after ? 2 * o->x - last_cx : o->x;
                    ys[0] = after ? 2 * o->y - last_cy : o->y;
                    xs[1] = v[0] + ox;
                    ys[1] = v[1] + oy;
                }
                else
                {
                    xs[0] = v[0] + ox;
                    ys[0] = v[1] + oy;
                    xs[1] = v[2] + ox;
                    ys[1] = v[3] + oy;
                }
                last_cx = xs[0];
                last_cy = ys[0];
                ok = curve_to(r, o, xs, ys, 2, at);
                break;
            }
            default:
                ok = arc_to(r, o, v[0], v[1], rotation, flags[0], flags[1], v[5] + ox, v[6] + oy,
                            at);
                break;
        }
        if (!ok)
        {
            return false;
        }
        last = upper;
    }
    return true;
}

/* An ellipse as four arcs of 90 degrees, clockwise from its right, closed. */
static bool ellipse_outline(reader *r, outline *o, double cx, double cy, double rx, double ry,
                            size_t at)
{
    const double k = 0.5522847498307936; /* 4/3 (sqrt(2) - 1). */
    if (!move_to(r, o, cx + rx, cy, at))
    {
        return false;
    }
    const double quarter[4][6] = {{cx + rx, cy + k * ry, cx + k * rx, cy + ry, cx, cy + ry},
                                  {cx - k * rx, cy + ry, cx - rx, cy + k * ry, cx - rx, cy},
                                  {cx - rx, cy - k * ry, cx - k * rx, cy - ry, cx, cy - ry},
                                  {cx + k * rx, cy - ry, cx + rx, cy - k * ry, cx + rx, cy}};
    for (size_t q = 0; q < 4; ++q)
    {
        const double xs[3] = {quarter[q][0], quarter[q][2], quarter[q][4]};
        const double ys[3] = {quarter[q][1], quarter[q][3], quarter[q][5]};
        if (!curve_to(r, o, xs, ys, 3, at))
        {
            return false;
        }
    }
    return close_path(r, o, at);
}

/* A number attribute's value, `fallback` when absent. */
static bool coordinate(reader *r, size_t at, const char *name, double fallback, double *out)
{
    const attribute *a = find(r, at, name);
    if (!a)
    {
        *out = fallback;
        return true;
    }
    return decode(r, a, r->value) && length_value(r, r->value, out, a->name.start);
}

/* A list of numbers (polyline, polygon points). */
static bool points_outline(reader *r, outline *o, const char *s, bool closed, size_t at)
{
    unsigned pairs = 0;
    skip_separators(&s, false);
    while (*s)
    {
        decimal x;
        decimal y;
        if (!number(&s, &x))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        skip_separators(&s, true);
        if (!number(&s, &y))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        skip_separators(&s, true);
        if (magnitude(x.value) > SVG_COORDINATE || magnitude(y.value) > SVG_COORDINATE)
        {
            return refuse_at(r, LITRYN_SVG_BOUND, at);
        }
        if (!(pairs ? line_to(r, o, x.value, y.value, at) : move_to(r, o, x.value, y.value, at)))
        {
            return false;
        }
        ++pairs;
    }
    return !closed || pairs < 2 || close_path(r, o, at);
}

/* A shape element's outline. Nothing for a shape SVG does not render (a zero size). */
static bool shape_outline(reader *r, size_t at, outline *o)
{
    const node *n = &r->nodes[at];
    const size_t where = n->offset;
    const span name = n->local;
    if (span_is(r, name, "path"))
    {
        const attribute *d = find(r, at, "d");
        if (!d)
        {
            return true;
        }
        /* A path's data may be long: decoded in place, it holds no references to expand. */
        if (d->value.length > SVG_VALUE)
        {
            for (size_t k = d->value.start; k < d->value.start + d->value.length; ++k)
            {
                if (r->bytes[k] == '&')
                {
                    return refuse_at(r, LITRYN_SVG_BOUND, d->name.start);
                }
            }
            char *copy;
            if (!grab(r, d->value.length + 1, (void **)&copy))
            {
                return false;
            }
            for (size_t k = 0; k < d->value.length; ++k)
            {
                const char c = (char)r->bytes[d->value.start + k];
                copy[k] = is_space((unsigned char)c) ? ' ' : c;
            }
            copy[d->value.length] = 0;
            const bool ok = path_data(r, o, copy, d->name.start);
            drop(r, copy, d->value.length + 1);
            return ok;
        }
        char data[SVG_VALUE + 1];
        return decode(r, d, data) && path_data(r, o, data, d->name.start);
    }
    if (span_is(r, name, "rect"))
    {
        double x;
        double y;
        double w;
        double h;
        double rx;
        double ry;
        if (!coordinate(r, at, "x", 0, &x) || !coordinate(r, at, "y", 0, &y) ||
            !coordinate(r, at, "width", 0, &w) || !coordinate(r, at, "height", 0, &h) ||
            !coordinate(r, at, "rx", -1, &rx) || !coordinate(r, at, "ry", -1, &ry))
        {
            return false;
        }
        if (w < 0 || h < 0 || (rx < 0 && rx != -1) || (ry < 0 && ry != -1))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, where);
        }
        if (w == 0 || h == 0)
        {
            return true;
        }
        /* rx and ry: each the other when one is absent, each at most half its side. */
        rx = rx == -1 ? (ry == -1 ? 0 : ry) : rx;
        ry = ry == -1 ? rx : ry;
        rx = rx > w / 2 ? w / 2 : rx;
        ry = ry > h / 2 ? h / 2 : ry;
        if (rx == 0 || ry == 0)
        {
            return move_to(r, o, x, y, where) && line_to(r, o, x + w, y, where) &&
                   line_to(r, o, x + w, y + h, where) && line_to(r, o, x, y + h, where) &&
                   close_path(r, o, where);
        }
        const double k = 0.5522847498307936;
        const double corners[4][2] = {
            {x + w - rx, y + ry}, {x + w - rx, y + h - ry}, {x + rx, y + h - ry}, {x + rx, y + ry}};
        if (!move_to(r, o, x + rx, y, where))
        {
            return false;
        }
        /* Clockwise: top edge, top-right corner, right edge, and so on. */
        static const double turns[4][4] = {
            {0, -1, 1, 0}, {1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}};
        for (size_t q = 0; q < 4; ++q)
        {
            const double cx = corners[q][0];
            const double cy = corners[q][1];
            const double sx = cx + turns[q][0] * rx;
            const double sy = cy + turns[q][1] * ry;
            const double ex = cx + turns[q][2] * rx;
            const double ey = cy + turns[q][3] * ry;
            if ((sx != o->x || sy != o->y) && !line_to(r, o, sx, sy, where))
            {
                return false;
            }
            const double xs[3] = {sx + k * (ex - cx), ex + k * (sx - cx), ex};
            const double ys[3] = {sy + k * (ey - cy), ey + k * (sy - cy), ey};
            if (!curve_to(r, o, xs, ys, 3, where))
            {
                return false;
            }
        }
        return close_path(r, o, where);
    }
    if (span_is(r, name, "circle") || span_is(r, name, "ellipse"))
    {
        const bool circle = span_is(r, name, "circle");
        double cx;
        double cy;
        double rx;
        double ry;
        if (!coordinate(r, at, "cx", 0, &cx) || !coordinate(r, at, "cy", 0, &cy) ||
            !coordinate(r, at, circle ? "r" : "rx", 0, &rx) ||
            !coordinate(r, at, circle ? "r" : "ry", 0, &ry))
        {
            return false;
        }
        if (rx < 0 || ry < 0)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, where);
        }
        return rx == 0 || ry == 0 || ellipse_outline(r, o, cx, cy, rx, ry, where);
    }
    if (span_is(r, name, "line"))
    {
        double x1;
        double y1;
        double x2;
        double y2;
        return coordinate(r, at, "x1", 0, &x1) && coordinate(r, at, "y1", 0, &y1) &&
               coordinate(r, at, "x2", 0, &x2) && coordinate(r, at, "y2", 0, &y2) &&
               move_to(r, o, x1, y1, where) && line_to(r, o, x2, y2, where);
    }
    const attribute *p = find(r, at, "points");
    if (!p)
    {
        return true;
    }
    return decode(r, p, r->value) &&
           points_outline(r, o, r->value, span_is(r, name, "polygon"), p->name.start);
}

/* ---- Style ---------------------------------------------------------------------------------- */

typedef enum paint_kind
{
    PAINT_NONE,
    PAINT_COLOUR,
    PAINT_CURRENT,
    PAINT_GRADIENT
} paint_kind;

typedef struct paint
{
    paint_kind kind;
    unsigned char rgb[3];
    size_t gradient;             /* A gradient element's node. */
    unsigned char fallback_kind; /* A gradient's fallback: 0 none given, 1 none, 2 a colour. */
    unsigned char fallback[3];
} paint;

typedef struct style
{
    paint fill, stroke;
    double fill_opacity, stroke_opacity, width, miter;
    unsigned char cap, join, color[3];
    bool even_odd, clip_even_odd;
    unsigned dash_count;
    double dash[2 * LITRYN_SVG_DASHES];
    /* Not inherited: */
    double opacity;
    size_t clip; /* A clipPath's node, or SIZE_MAX. */
    bool hidden; /* display: none. */
    bool has_transform;
    matrix transform;
    /* A stop's. */
    unsigned char stop[3];
    bool stop_current;
} style;

static const struct
{
    const char *name;
    uint32_t rgb;
} named_colours[] = {{"aliceblue", 0xf0f8ff},
                     {"antiquewhite", 0xfaebd7},
                     {"aqua", 0x00ffff},
                     {"aquamarine", 0x7fffd4},
                     {"azure", 0xf0ffff},
                     {"beige", 0xf5f5dc},
                     {"bisque", 0xffe4c4},
                     {"black", 0x000000},
                     {"blanchedalmond", 0xffebcd},
                     {"blue", 0x0000ff},
                     {"blueviolet", 0x8a2be2},
                     {"brown", 0xa52a2a},
                     {"burlywood", 0xdeb887},
                     {"cadetblue", 0x5f9ea0},
                     {"chartreuse", 0x7fff00},
                     {"chocolate", 0xd2691e},
                     {"coral", 0xff7f50},
                     {"cornflowerblue", 0x6495ed},
                     {"cornsilk", 0xfff8dc},
                     {"crimson", 0xdc143c},
                     {"cyan", 0x00ffff},
                     {"darkblue", 0x00008b},
                     {"darkcyan", 0x008b8b},
                     {"darkgoldenrod", 0xb8860b},
                     {"darkgray", 0xa9a9a9},
                     {"darkgreen", 0x006400},
                     {"darkgrey", 0xa9a9a9},
                     {"darkkhaki", 0xbdb76b},
                     {"darkmagenta", 0x8b008b},
                     {"darkolivegreen", 0x556b2f},
                     {"darkorange", 0xff8c00},
                     {"darkorchid", 0x9932cc},
                     {"darkred", 0x8b0000},
                     {"darksalmon", 0xe9967a},
                     {"darkseagreen", 0x8fbc8f},
                     {"darkslateblue", 0x483d8b},
                     {"darkslategray", 0x2f4f4f},
                     {"darkslategrey", 0x2f4f4f},
                     {"darkturquoise", 0x00ced1},
                     {"darkviolet", 0x9400d3},
                     {"deeppink", 0xff1493},
                     {"deepskyblue", 0x00bfff},
                     {"dimgray", 0x696969},
                     {"dimgrey", 0x696969},
                     {"dodgerblue", 0x1e90ff},
                     {"firebrick", 0xb22222},
                     {"floralwhite", 0xfffaf0},
                     {"forestgreen", 0x228b22},
                     {"fuchsia", 0xff00ff},
                     {"gainsboro", 0xdcdcdc},
                     {"ghostwhite", 0xf8f8ff},
                     {"gold", 0xffd700},
                     {"goldenrod", 0xdaa520},
                     {"gray", 0x808080},
                     {"grey", 0x808080},
                     {"green", 0x008000},
                     {"greenyellow", 0xadff2f},
                     {"honeydew", 0xf0fff0},
                     {"hotpink", 0xff69b4},
                     {"indianred", 0xcd5c5c},
                     {"indigo", 0x4b0082},
                     {"ivory", 0xfffff0},
                     {"khaki", 0xf0e68c},
                     {"lavender", 0xe6e6fa},
                     {"lavenderblush", 0xfff0f5},
                     {"lawngreen", 0x7cfc00},
                     {"lemonchiffon", 0xfffacd},
                     {"lightblue", 0xadd8e6},
                     {"lightcoral", 0xf08080},
                     {"lightcyan", 0xe0ffff},
                     {"lightgoldenrodyellow", 0xfafad2},
                     {"lightgray", 0xd3d3d3},
                     {"lightgreen", 0x90ee90},
                     {"lightgrey", 0xd3d3d3},
                     {"lightpink", 0xffb6c1},
                     {"lightsalmon", 0xffa07a},
                     {"lightseagreen", 0x20b2aa},
                     {"lightskyblue", 0x87cefa},
                     {"lightslategray", 0x778899},
                     {"lightslategrey", 0x778899},
                     {"lightsteelblue", 0xb0c4de},
                     {"lightyellow", 0xffffe0},
                     {"lime", 0x00ff00},
                     {"limegreen", 0x32cd32},
                     {"linen", 0xfaf0e6},
                     {"magenta", 0xff00ff},
                     {"maroon", 0x800000},
                     {"mediumaquamarine", 0x66cdaa},
                     {"mediumblue", 0x0000cd},
                     {"mediumorchid", 0xba55d3},
                     {"mediumpurple", 0x9370db},
                     {"mediumseagreen", 0x3cb371},
                     {"mediumslateblue", 0x7b68ee},
                     {"mediumspringgreen", 0x00fa9a},
                     {"mediumturquoise", 0x48d1cc},
                     {"mediumvioletred", 0xc71585},
                     {"midnightblue", 0x191970},
                     {"mintcream", 0xf5fffa},
                     {"mistyrose", 0xffe4e1},
                     {"moccasin", 0xffe4b5},
                     {"navajowhite", 0xffdead},
                     {"navy", 0x000080},
                     {"oldlace", 0xfdf5e6},
                     {"olive", 0x808000},
                     {"olivedrab", 0x6b8e23},
                     {"orange", 0xffa500},
                     {"orangered", 0xff4500},
                     {"orchid", 0xda70d6},
                     {"palegoldenrod", 0xeee8aa},
                     {"palegreen", 0x98fb98},
                     {"paleturquoise", 0xafeeee},
                     {"palevioletred", 0xdb7093},
                     {"papayawhip", 0xffefd5},
                     {"peachpuff", 0xffdab9},
                     {"peru", 0xcd853f},
                     {"pink", 0xffc0cb},
                     {"plum", 0xdda0dd},
                     {"powderblue", 0xb0e0e6},
                     {"purple", 0x800080},
                     {"rebeccapurple", 0x663399},
                     {"red", 0xff0000},
                     {"rosybrown", 0xbc8f8f},
                     {"royalblue", 0x4169e1},
                     {"saddlebrown", 0x8b4513},
                     {"salmon", 0xfa8072},
                     {"sandybrown", 0xf4a460},
                     {"seagreen", 0x2e8b57},
                     {"seashell", 0xfff5ee},
                     {"sienna", 0xa0522d},
                     {"silver", 0xc0c0c0},
                     {"skyblue", 0x87ceeb},
                     {"slateblue", 0x6a5acd},
                     {"slategray", 0x708090},
                     {"slategrey", 0x708090},
                     {"snow", 0xfffafa},
                     {"springgreen", 0x00ff7f},
                     {"steelblue", 0x4682b4},
                     {"tan", 0xd2b48c},
                     {"teal", 0x008080},
                     {"thistle", 0xd8bfd8},
                     {"tomato", 0xff6347},
                     {"turquoise", 0x40e0d0},
                     {"violet", 0xee82ee},
                     {"wheat", 0xf5deb3},
                     {"white", 0xffffff},
                     {"whitesmoke", 0xf5f5f5},
                     {"yellow", 0xffff00},
                     {"yellowgreen", 0x9acd32}};

static int hex_value(char c)
{
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

/* Trailing spaces off a value in place; leading ones skipped. */
static const char *trimmed(char *s)
{
    while (*s == ' ')
    {
        ++s;
    }
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ')
    {
        s[--n] = 0;
    }
    return s;
}

/* A colour: #rgb, #rrggbb, rgb(…) of numbers or percentages, or a name; `currentColor` sets
 * *current. A colour with transparency, or another form, is refused. */
static bool colour(reader *r, const char *s, unsigned char rgb[3], bool *current, size_t at)
{
    *current = false;
    if (!strcmp(s, "currentColor") || !strcmp(s, "currentcolor"))
    {
        *current = true;
        return true;
    }
    if (s[0] == '#')
    {
        const size_t n = strlen(s + 1);
        if (n != 3 && n != 6)
        {
            return refuse_at(r, n == 4 || n == 8 ? LITRYN_SVG_UNSUPPORTED : LITRYN_SVG_MALFORMED,
                             at);
        }
        for (size_t i = 0; i < 3; ++i)
        {
            const int hi = hex_value(s[1 + (n == 3 ? i : 2 * i)]);
            const int lo = hex_value(s[1 + (n == 3 ? i : 2 * i + 1)]);
            if (hi < 0 || lo < 0)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            rgb[i] = (unsigned char)(hi * 16 + lo);
        }
        return true;
    }
    if (!strncmp(s, "rgb(", 4))
    {
        const char *p = s + 4;
        for (size_t i = 0; i < 3; ++i)
        {
            skip_separators(&p, false);
            decimal d;
            if (!number(&p, &d))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            double v = d.value;
            if (*p == '%')
            {
                v = v * 255 / 100;
                ++p;
            }
            v = v < 0 ? 0 : v > 255 ? 255 : v;
            rgb[i] = (unsigned char)(v + 0.5);
            skip_separators(&p, i < 2);
        }
        return !strcmp(p, ")") || refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    if (!strncmp(s, "rgba(", 5) || !strncmp(s, "hsl", 3))
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
    }
    char lower[32];
    size_t n = 0;
    for (; s[n] && n + 1 < sizeof(lower); ++n)
    {
        lower[n] = (char)(s[n] >= 'A' && s[n] <= 'Z' ? s[n] + 32 : s[n]);
    }
    lower[n] = 0;
    for (size_t k = 0; k < sizeof(named_colours) / sizeof(named_colours[0]); ++k)
    {
        if (!strcmp(lower, named_colours[k].name))
        {
            rgb[0] = (unsigned char)(named_colours[k].rgb >> 16);
            rgb[1] = (unsigned char)(named_colours[k].rgb >> 8);
            rgb[2] = (unsigned char)named_colours[k].rgb;
            return true;
        }
    }
    return refuse_at(r, LITRYN_SVG_MALFORMED, at);
}

/* The node an `#id` names, or SIZE_MAX. */
static size_t named(const reader *r, const char *id)
{
    const size_t n = strlen(id);
    for (size_t i = 0; i < r->node_count; ++i)
    {
        const attribute *a = find(r, i, "id");
        if (a && a->value.length == n && !memcmp(r->bytes + a->value.start, id, n) &&
            r->nodes[i].svg)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* `url(#id)`: the id, written into `id`. Anything else in url() is a reference outside. */
static bool url(reader *r, const char **s, char *id, size_t size, size_t at)
{
    const char *p = *s + 4;
    while (*p == ' ')
    {
        ++p;
    }
    const char quote = *p == '"' || *p == '\'' ? *p : 0;
    p += quote != 0;
    if (*p != '#')
    {
        return refuse_at(r, LITRYN_SVG_REFERENCE, at);
    }
    ++p;
    size_t n = 0;
    while (*p && *p != ')' && *p != quote && *p != ' ')
    {
        if (n + 1 >= size)
        {
            return refuse_at(r, LITRYN_SVG_BOUND, at);
        }
        id[n++] = *p++;
    }
    id[n] = 0;
    if (quote && *p++ != quote)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    while (*p == ' ')
    {
        ++p;
    }
    if (*p != ')' || !n)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    *s = p + 1;
    return true;
}

static bool paint_value(reader *r, const char *s, paint *out, size_t at)
{
    if (!strcmp(s, "none") || !strcmp(s, "transparent"))
    {
        out->kind = PAINT_NONE;
        return true;
    }
    if (!strncmp(s, "url(", 4))
    {
        char id[256];
        if (!url(r, &s, id, sizeof(id), at))
        {
            return false;
        }
        while (*s == ' ')
        {
            ++s;
        }
        const size_t target = named(r, id);
        paint fallback = {0};
        bool current = false;
        unsigned char kind = 0;
        if (*s)
        {
            if (!strcmp(s, "none"))
            {
                kind = 1;
            }
            else if (!colour(r, s, fallback.rgb, &current, at))
            {
                return false;
            }
            else
            {
                kind = current ? 3 : 2;
            }
        }
        if (target == SIZE_MAX || (!span_is(r, r->nodes[target].local, "linearGradient") &&
                                   !span_is(r, r->nodes[target].local, "radialGradient")))
        {
            if (target != SIZE_MAX && span_is(r, r->nodes[target].local, "pattern"))
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
            }
            /* A missing paint server: its fallback, or the document is in error. */
            if (!kind)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            out->kind = kind == 1 ? PAINT_NONE : kind == 3 ? PAINT_CURRENT : PAINT_COLOUR;
            memcpy(out->rgb, fallback.rgb, 3);
            return true;
        }
        out->kind = PAINT_GRADIENT;
        out->gradient = target;
        out->fallback_kind = kind;
        memcpy(out->fallback, fallback.rgb, 3);
        return true;
    }
    bool current = false;
    if (!colour(r, s, out->rgb, &current, at))
    {
        return false;
    }
    out->kind = current ? PAINT_CURRENT : PAINT_COLOUR;
    return true;
}

static bool unit_value(reader *r, const char *s, double *out, size_t at)
{
    decimal d;
    const char *p = s;
    if (!number(&p, &d))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    double v = d.value;
    if (*p == '%')
    {
        v /= 100;
        ++p;
    }
    if (*p)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    /* Below a billionth, which paint writes as zero, it is none. */
    *out = v < 1e-9 ? 0 : v > 1 ? 1 : v;
    return true;
}

/* Attributes and properties that cannot change the picture this draws, read for nothing. */
static bool ignored(const char *name)
{
    static const char *const names[] = {"id",
                                        "class",
                                        "version",
                                        "baseProfile",
                                        "enable-background",
                                        "shape-rendering",
                                        "color-rendering",
                                        "image-rendering",
                                        "text-rendering",
                                        "color-interpolation",
                                        "color-interpolation-filters",
                                        "pointer-events",
                                        "cursor",
                                        "focusable",
                                        "tabindex",
                                        "role",
                                        "lang",
                                        "font-family",
                                        "font-size",
                                        "font-weight",
                                        "font-style",
                                        "font-variant",
                                        "font-stretch",
                                        "font",
                                        "letter-spacing",
                                        "word-spacing",
                                        "text-anchor",
                                        "dominant-baseline",
                                        "alignment-baseline",
                                        "baseline-shift",
                                        "writing-mode",
                                        "direction",
                                        "unicode-bidi",
                                        "text-decoration",
                                        "kerning",
                                        "overflow",
                                        "zoomAndPan",
                                        "contentScriptType",
                                        "contentStyleType",
                                        "x",
                                        "y",
                                        "width",
                                        "height",
                                        "viewBox",
                                        "preserveAspectRatio",
                                        "isolation",
                                        NULL};
    for (size_t k = 0; names[k]; ++k)
    {
        if (!strcmp(name, names[k]))
        {
            return true;
        }
    }
    return !strncmp(name, "aria-", 5) || !strncmp(name, "data-", 5);
}

/* One property, from a presentation attribute or a declaration of `style`. */
static bool property(reader *r, style *st, const char *name, char *raw, size_t at, size_t element)
{
    const char *v = trimmed(raw);
    if (!strcmp(v, "inherit"))
    {
        /* An inherited property keeps its parent's value; the others are refused. */
        static const char *const own[] = {"opacity",    "clip-path",    "display", "transform",
                                          "stop-color", "stop-opacity", NULL};
        for (size_t k = 0; own[k]; ++k)
        {
            if (!strcmp(name, own[k]))
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
            }
        }
        return true;
    }
    if (!strncmp(name, "on", 2))
    {
        return refuse_at(r, LITRYN_SVG_SCRIPT, at);
    }
    if (!strcmp(name, "fill") || !strcmp(name, "stroke"))
    {
        return paint_value(r, v, !strcmp(name, "fill") ? &st->fill : &st->stroke, at);
    }
    if (!strcmp(name, "fill-opacity") || !strcmp(name, "stroke-opacity") ||
        !strcmp(name, "opacity"))
    {
        double *slot = !strcmp(name, "opacity")        ? &st->opacity
                       : !strcmp(name, "fill-opacity") ? &st->fill_opacity
                                                       : &st->stroke_opacity;
        return unit_value(r, v, slot, at);
    }
    if (!strcmp(name, "fill-rule") || !strcmp(name, "clip-rule"))
    {
        const bool odd = !strcmp(v, "evenodd");
        if (!odd && strcmp(v, "nonzero"))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        *(!strcmp(name, "fill-rule") ? &st->even_odd : &st->clip_even_odd) = odd;
        return true;
    }
    if (!strcmp(name, "stroke-width"))
    {
        double w;
        if (!length_value(r, v, &w, at))
        {
            return false;
        }
        if (w < 0)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        st->width = w;
        return true;
    }
    if (!strcmp(name, "stroke-miterlimit"))
    {
        decimal d;
        const char *p = v;
        if (!number(&p, &d) || *p || d.value < 1 || d.value > 1000)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        st->miter = d.value;
        return true;
    }
    if (!strcmp(name, "stroke-linecap") || !strcmp(name, "stroke-linejoin"))
    {
        static const char *const caps[3] = {"butt", "round", "square"};
        static const char *const joins[3] = {"miter", "round", "bevel"};
        const bool cap = !strcmp(name, "stroke-linecap");
        for (unsigned char k = 0; k < 3; ++k)
        {
            if (!strcmp(v, cap ? caps[k] : joins[k]))
            {
                *(cap ? &st->cap : &st->join) = k;
                return true;
            }
        }
        return refuse_at(r,
                         !cap && (!strcmp(v, "miter-clip") || !strcmp(v, "arcs"))
                             ? LITRYN_SVG_UNSUPPORTED
                             : LITRYN_SVG_MALFORMED,
                         at);
    }
    if (!strcmp(name, "stroke-dasharray"))
    {
        st->dash_count = 0;
        if (!strcmp(v, "none"))
        {
            return true;
        }
        const char *p = v;
        double sum = 0;
        while (*p)
        {
            double d;
            if (st->dash_count == LITRYN_SVG_DASHES)
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
            }
            if (!length_of(r, &p, &d, at))
            {
                return false;
            }
            if (d < 0)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, at);
            }
            st->dash[st->dash_count++] = d;
            sum += d;
            skip_separators(&p, true);
        }
        if (sum == 0)
        {
            st->dash_count = 0; /* Solid. */
        }
        for (unsigned k = 0; k < st->dash_count; ++k)
        {
            /* A dash paint writes as zero, below a billionth, is refused as a zero one is. */
            if (st->dash[k] < 1e-9)
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
            }
        }
        if (st->dash_count % 2)
        {
            for (unsigned k = 0; k < st->dash_count; ++k)
            {
                st->dash[st->dash_count + k] = st->dash[k];
            }
            st->dash_count *= 2;
        }
        return true;
    }
    if (!strcmp(name, "stroke-dashoffset"))
    {
        double d;
        return length_value(r, v, &d, at) && (d == 0 || refuse_at(r, LITRYN_SVG_UNSUPPORTED, at));
    }
    if (!strcmp(name, "color"))
    {
        bool current;
        return colour(r, v, st->color, &current, at);
    }
    if (!strcmp(name, "display"))
    {
        st->hidden = !strcmp(v, "none");
        return true;
    }
    if (!strcmp(name, "visibility"))
    {
        return !strcmp(v, "visible") || refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
    }
    if (!strcmp(name, "clip-path"))
    {
        if (!strcmp(v, "none"))
        {
            st->clip = SIZE_MAX;
            return true;
        }
        if (strncmp(v, "url(", 4))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
        }
        char id[256];
        const char *p = v;
        if (!url(r, &p, id, sizeof(id), at))
        {
            return false;
        }
        const size_t target = named(r, id);
        if (*p || target == SIZE_MAX || !span_is(r, r->nodes[target].local, "clipPath"))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, at);
        }
        st->clip = target;
        return true;
    }
    if (!strcmp(name, "transform"))
    {
        st->has_transform = true;
        return transform_list(r, v, &st->transform, at);
    }
    if (!strcmp(name, "stop-color"))
    {
        return colour(r, v, st->stop, &st->stop_current, at);
    }
    if (!strcmp(name, "stop-opacity"))
    {
        double o;
        return unit_value(r, v, &o, at) && (o == 1 || refuse_at(r, LITRYN_SVG_UNSUPPORTED, at));
    }
    if (!strcmp(name, "filter") || !strcmp(name, "mask"))
    {
        return !strcmp(v, "none") || refuse_at(r, LITRYN_SVG_EFFECT, at);
    }
    if (!strcmp(name, "mix-blend-mode"))
    {
        return !strcmp(v, "normal") || refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
    }
    if (ignored(name))
    {
        return true;
    }
    (void)element;
    return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
}

/* The geometry attributes each element reads itself. */
static bool geometry_attribute(const reader *r, size_t at, const char *name)
{
    static const char *const shared[] = {"d",
                                         "x",
                                         "y",
                                         "width",
                                         "height",
                                         "rx",
                                         "ry",
                                         "cx",
                                         "cy",
                                         "r",
                                         "x1",
                                         "y1",
                                         "x2",
                                         "y2",
                                         "points",
                                         "offset",
                                         "gradientUnits",
                                         "gradientTransform",
                                         "spreadMethod",
                                         "fx",
                                         "fy",
                                         "fr",
                                         "clipPathUnits",
                                         NULL};
    (void)r;
    (void)at;
    for (size_t k = 0; shared[k]; ++k)
    {
        if (!strcmp(name, shared[k]))
        {
            return true;
        }
    }
    return false;
}

/* An element's own style over its parent's: presentation attributes, then `style`. */
static bool style_of(reader *r, size_t at, const style *parent, style *out)
{
    *out = *parent;
    out->opacity = 1;
    out->clip = SIZE_MAX;
    out->hidden = false;
    out->has_transform = false;
    out->transform = identity;
    out->stop[0] = out->stop[1] = out->stop[2] = 0;
    out->stop_current = false;
    const node *n = &r->nodes[at];
    const attribute *declared = NULL;
    for (size_t k = 0; k < n->attribute_count; ++k)
    {
        const attribute *a = &r->attributes[n->attributes + k];
        if (a->space == 1 || a->space == 3 || a->space == 4)
        {
            continue; /* Declarations, xml:space and other namespaces' attributes. */
        }
        if (a->space == 2 || span_is(r, a->name, "href"))
        {
            continue; /* References: each element reads its own. */
        }
        char name[64];
        if (a->name.length >= sizeof(name))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, a->name.start);
        }
        memcpy(name, r->bytes + a->name.start, a->name.length);
        name[a->name.length] = 0;
        if (!strcmp(name, "style"))
        {
            declared = a;
            continue;
        }
        if (!strncmp(name, "on", 2))
        {
            return refuse_at(r, LITRYN_SVG_SCRIPT, a->name.start);
        }
        if (geometry_attribute(r, at, name) || !strcmp(name, "transform") ||
            !strcmp(name, "gradientTransform"))
        {
            if (!strcmp(name, "transform") &&
                (!decode(r, a, r->value) || !property(r, out, name, r->value, a->name.start, at)))
            {
                return false;
            }
            continue;
        }
        if (!strcmp(name, "requiredFeatures") || !strcmp(name, "requiredExtensions") ||
            !strcmp(name, "systemLanguage") || !strncmp(name, "marker", 6) ||
            !strcmp(name, "paint-order") || !strcmp(name, "vector-effect") ||
            !strcmp(name, "transform-origin") || !strcmp(name, "transform-box") ||
            !strcmp(name, "pathLength"))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, a->name.start);
        }
        if (!decode(r, a, r->value) || !property(r, out, name, r->value, a->name.start, at))
        {
            return false;
        }
    }
    if (!declared)
    {
        return true;
    }
    /* `style`: declarations `name: value` separated by semicolons; anything of a style sheet
     * (comments, at-rules, !important, braces) is refused. */
    if (!decode(r, declared, r->second))
    {
        return false;
    }
    const size_t where = declared->name.start;
    char *p = r->second;
    while (*p)
    {
        char *end = strchr(p, ';');
        if (end)
        {
            *end = 0;
        }
        char *colon = strchr(p, ':');
        if (strpbrk(p, "{}@\\!") || strstr(p, "/*"))
        {
            return refuse_at(r, LITRYN_SVG_STYLE, where);
        }
        const char *blank = trimmed(p);
        if (*blank)
        {
            if (!colon)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, where);
            }
            *colon = 0;
            char name[64];
            const char *key = trimmed(p);
            if (strlen(key) >= sizeof(name))
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, where);
            }
            strcpy(name, key);
            for (char *c = name; *c; ++c)
            {
                *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
            }
            if (!strcmp(name, "paint-order") || !strcmp(name, "vector-effect") ||
                !strncmp(name, "marker", 6) || !strcmp(name, "transform-origin") ||
                !strcmp(name, "transform-box"))
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, where);
            }
            if (!strcmp(name, "transform"))
            {
                return refuse_at(r, LITRYN_SVG_STYLE, where); /* CSS transforms differ. */
            }
            if (!property(r, out, name, colon + 1, where, at))
            {
                return false;
            }
        }
        if (!end)
        {
            break;
        }
        p = end + 1;
    }
    return true;
}

/* ---- Drawing -------------------------------------------------------------------------------- */

static bool add_item(reader *r, litryn_svg_item item)
{
    if (r->item_count >= r->item_limit)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, item.offset);
    }
    if (!grow(r, (void **)&r->items, &r->item_capacity, r->item_count, sizeof(litryn_svg_item)))
    {
        return false;
    }
    r->items[r->item_count++] = item;
    return true;
}

static bool open_scope(reader *r, matrix m, double opacity, size_t clip_first, size_t clip_count,
                       bool clip_even_odd, size_t at)
{
    if (++r->scope_depth > SVG_SCOPES)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, at);
    }
    litryn_svg_item item = {.kind = LITRYN_SVG_OPEN,
                            .offset = at,
                            .clip_first = clip_first,
                            .clip_count = clip_count,
                            .clip_even_odd = clip_even_odd};
    const double values[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
    int64_t *slots[6] = {&item.matrix.a, &item.matrix.b, &item.matrix.c,
                         &item.matrix.d, &item.matrix.e, &item.matrix.f};
    for (size_t k = 0; k < 6; ++k)
    {
        if (magnitude(values[k]) > SVG_COORDINATE || !fixed(r, values[k], slots[k], at))
        {
            return refuse_at(r, LITRYN_SVG_BOUND, at);
        }
    }
    if (!fixed(r, opacity, &item.opacity, at))
    {
        return false;
    }
    return add_item(r, item);
}

static bool close_scope(reader *r, size_t at)
{
    --r->scope_depth;
    return add_item(r, (litryn_svg_item){.kind = LITRYN_SVG_CLOSE, .offset = at});
}

/* A gradient attribute through the gradient's references: the nearest element writing it. */
static const attribute *gradient_attribute(reader *r, size_t g, const char *name, size_t *from)
{
    for (unsigned k = 0; g != SIZE_MAX && k <= SVG_REFERENCES; ++k)
    {
        const attribute *a = find(r, g, name);
        if (a)
        {
            *from = g;
            return a;
        }
        const attribute *h = href_of(r, g);
        if (!h)
        {
            return NULL;
        }
        if (!decode(r, h, r->value) || r->value[0] != '#')
        {
            return NULL;
        }
        const size_t next = named(r, r->value + 1);
        g = next != SIZE_MAX && (span_is(r, r->nodes[next].local, "linearGradient") ||
                                 span_is(r, r->nodes[next].local, "radialGradient"))
                ? next
                : SIZE_MAX;
    }
    return NULL;
}

/* A gradient coordinate: a number, or a percentage (of the box, or refused in user space). */
static bool gradient_number(reader *r, size_t g, const char *name, double fallback, bool box,
                            double *out)
{
    size_t from;
    const attribute *a = gradient_attribute(r, g, name, &from);
    if (r->result != LITRYN_OK)
    {
        return false;
    }
    if (!a)
    {
        *out = fallback;
        return true;
    }
    if (!decode(r, a, r->value))
    {
        return false;
    }
    const char *s = trimmed(r->value);
    decimal d;
    if (!number(&s, &d))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, a->name.start);
    }
    double v = d.value;
    if (*s == '%')
    {
        if (!box)
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, a->name.start);
        }
        v /= 100;
        ++s;
    }
    else if (!box)
    {
        s = trimmed(r->value);
        if (!length_value(r, s, &v, a->name.start))
        {
            return false;
        }
        s = "";
    }
    if (*s)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, a->name.start);
    }
    if (magnitude(v) > SVG_COORDINATE)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, a->name.start);
    }
    *out = v;
    return true;
}

/* A fill's gradient onto the shape whose exact bounds are `box`: its stops, and its geometry in
 * the shape's user units. A gradient with no stops paints nothing (*none), one stop a colour. */
static bool gradient_fill(reader *r, size_t g, const double box[4], litryn_svg_item *item,
                          bool *none)
{
    *none = false;
    const bool radial = span_is(r, r->nodes[g].local, "radialGradient");
    size_t from;
    const size_t at = r->nodes[g].offset;
    const attribute *units = gradient_attribute(r, g, "gradientUnits", &from);
    const attribute *spread = gradient_attribute(r, g, "spreadMethod", &from);
    const attribute *transform = gradient_attribute(r, g, "gradientTransform", &from);
    if (r->result != LITRYN_OK)
    {
        return false;
    }
    bool user = false;
    if (units)
    {
        if (!decode(r, units, r->value))
        {
            return false;
        }
        const char *v = trimmed(r->value);
        user = !strcmp(v, "userSpaceOnUse");
        if (!user && strcmp(v, "objectBoundingBox"))
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, units->name.start);
        }
    }
    if (spread)
    {
        if (!decode(r, spread, r->value))
        {
            return false;
        }
        if (strcmp(trimmed(r->value), "pad"))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, spread->name.start);
        }
    }
    matrix t = identity;
    if (transform && (!decode(r, transform, r->value) ||
                      !transform_list(r, r->value, &t, transform->name.start)))
    {
        return false;
    }
    /* The stops: of the nearest gradient in the chain that has any. */
    size_t holder = g;
    for (unsigned k = 0; holder != SIZE_MAX; ++k)
    {
        bool any = false;
        for (size_t c = r->nodes[holder].first_child; c != SIZE_MAX; c = r->nodes[c].next)
        {
            any = any || (r->nodes[c].svg && span_is(r, r->nodes[c].local, "stop"));
        }
        if (any || k == SVG_REFERENCES)
        {
            break;
        }
        const attribute *h = href_of(r, holder);
        if (!h)
        {
            holder = SIZE_MAX;
            break;
        }
        if (!decode(r, h, r->value))
        {
            return false;
        }
        if (r->value[0] != '#')
        {
            return refuse_at(r, LITRYN_SVG_REFERENCE, h->name.start);
        }
        holder = named(r, r->value + 1);
        if (holder == SIZE_MAX)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, h->name.start);
        }
    }
    unsigned count = 0;
    double last = 0;
    unsigned char rgb[LITRYN_SVG_STOPS][3];
    uint64_t numerators[LITRYN_SVG_STOPS];
    uint64_t denominators[LITRYN_SVG_STOPS];
    for (size_t c = holder == SIZE_MAX ? SIZE_MAX : r->nodes[holder].first_child; c != SIZE_MAX;
         c = r->nodes[c].next)
    {
        if (!r->nodes[c].svg || !span_is(r, r->nodes[c].local, "stop"))
        {
            continue;
        }
        if (count == LITRYN_SVG_STOPS)
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[c].offset);
        }
        style base = {0};
        base.opacity = 1;
        style st;
        if (!style_of(r, c, &base, &st))
        {
            return false;
        }
        if (st.stop_current)
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[c].offset);
        }
        /* The offset, exactly: a decimal of at most nine places, or a percentage. */
        const attribute *o = find(r, c, "offset");
        uint64_t numerator = 0;
        uint64_t denominator = 1;
        if (o)
        {
            if (!decode(r, o, r->value))
            {
                return false;
            }
            const char *s = trimmed(r->value);
            decimal d;
            if (!number(&s, &d) || !d.exact || d.exponent > 0 || d.exponent < -9)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, o->name.start);
            }
            numerator = d.negative ? 0 : d.mantissa;
            for (int k = 0; k > d.exponent; --k)
            {
                denominator *= 10;
            }
            if (*s == '%')
            {
                denominator *= 100;
                ++s;
            }
            if (*s)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, o->name.start);
            }
            if (numerator > denominator)
            {
                numerator = denominator = 1;
            }
        }
        const double v = (double)numerator / (double)denominator;
        if (count && v < last)
        {
            /* Never decreasing: an earlier stop's offset. */
            numerator = numerators[count - 1];
            denominator = denominators[count - 1];
        }
        last = v > last ? v : last;
        memcpy(rgb[count], st.stop, 3);
        numerators[count] = numerator;
        denominators[count] = denominator;
        ++count;
    }
    if (count == 0)
    {
        *none = true;
        return true;
    }
    if (count == 1)
    {
        memcpy(item->rgb, rgb[0], 3);
        return true;
    }
    const double bw = box[2] - box[0];
    const double bh = box[3] - box[1];
    if (!user && (bw <= 0 || bh <= 0))
    {
        *none = true; /* A box of no area takes no bounding-box gradient. */
        return true;
    }
    const matrix to_user = user ? t : multiply((matrix){bw, 0, 0, bh, box[0], box[1]}, t);
    double geometry[4];
    if (radial)
    {
        double cx;
        double cy;
        double radius;
        double fx;
        double fy;
        double fr;
        if (!gradient_number(r, g, "cx", 0.5, !user, &cx) ||
            !gradient_number(r, g, "cy", 0.5, !user, &cy) ||
            !gradient_number(r, g, "r", 0.5, !user, &radius) ||
            !gradient_number(r, g, "fx", cx, !user, &fx) ||
            !gradient_number(r, g, "fy", cy, !user, &fy) ||
            !gradient_number(r, g, "fr", 0, !user, &fr))
        {
            return false;
        }
        if (fx != cx || fy != cy || fr != 0)
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
        }
        /* A circle stays one only under a similarity: a rotation, a uniform scale, a move. */
        const matrix m = to_user;
        const double scale_x = m.a * m.a + m.b * m.b;
        const double scale_y = m.c * m.c + m.d * m.d;
        const double skew = m.a * m.c + m.b * m.d;
        if (magnitude(scale_x - scale_y) > 1e-9 * (scale_x + scale_y) ||
            magnitude(skew) > 1e-9 * (scale_x + scale_y))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, at);
        }
        apply(m, cx, cy, &geometry[0], &geometry[1]);
        geometry[2] = radius * square_root(scale_x);
        geometry[3] = 0;
    }
    else
    {
        double x1;
        double y1;
        double x2;
        double y2;
        if (!gradient_number(r, g, "x1", 0, !user, &x1) ||
            !gradient_number(r, g, "y1", 0, !user, &y1) ||
            !gradient_number(r, g, "x2", 1, !user, &x2) ||
            !gradient_number(r, g, "y2", 0, !user, &y2))
        {
            return false;
        }
        /* Under any affine map a linear gradient stays one: its lines of equal colour, at right
         * angles to its vector, map to parallel lines; the new vector is at right angles to
         * them, from the start's image to the line through the end's image. */
        double px;
        double py;
        double qx;
        double qy;
        apply(to_user, x1, y1, &px, &py);
        apply(to_user, x2, y2, &qx, &qy);
        const double lx = -(y2 - y1);
        const double ly = x2 - x1;
        const double dx = to_user.a * lx + to_user.c * ly;
        const double dy = to_user.b * lx + to_user.d * ly;
        const double nx = -dy;
        const double ny = dx;
        const double nn = nx * nx + ny * ny;
        if (nn == 0)
        {
            *none = true;
            return true;
        }
        const double along = ((qx - px) * nx + (qy - py) * ny) / nn;
        geometry[0] = px;
        geometry[1] = py;
        geometry[2] = px + nx * along;
        geometry[3] = py + ny * along;
        if (geometry[0] == geometry[2] && geometry[1] == geometry[3])
        {
            /* No length: the last stop's colour. */
            memcpy(item->rgb, rgb[count - 1], 3);
            return true;
        }
    }
    item->gradient.count = count;
    item->gradient.radial = radial;
    for (size_t k = 0; k < 4; ++k)
    {
        if (magnitude(geometry[k]) > SVG_COORDINATE ||
            !fixed(r, geometry[k], &item->gradient.geometry[k], at))
        {
            return refuse_at(r, LITRYN_SVG_BOUND, at);
        }
    }
    for (unsigned k = 0; k < count; ++k)
    {
        memcpy(item->gradient.rgb[k], rgb[k], 3);
        item->gradient.at_numerator[k] = numerators[k];
        item->gradient.at_denominator[k] = denominators[k];
    }
    return true;
}

static bool refused_element(reader *r, size_t at);

/* A clip path: its one shape's outline, in the clipped element's user units. */
static bool clip_outline(reader *r, size_t c, size_t *first, size_t *count, bool *even_odd)
{
    const node *n = &r->nodes[c];
    style base = {0};
    base.opacity = 1;
    style own;
    if (!style_of(r, c, &base, &own))
    {
        return false;
    }
    const attribute *units = find(r, c, "clipPathUnits");
    if (units)
    {
        if (!decode(r, units, r->value))
        {
            return false;
        }
        if (strcmp(trimmed(r->value), "userSpaceOnUse"))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, units->name.start);
        }
    }
    if (own.clip != SIZE_MAX)
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, n->offset);
    }
    size_t shape = SIZE_MAX;
    for (size_t k = n->first_child; k != SIZE_MAX; k = r->nodes[k].next)
    {
        if (!r->nodes[k].svg)
        {
            continue;
        }
        if (!refused_element(r, k))
        {
            return false;
        }
        const span name = r->nodes[k].local;
        if (span_is(r, name, "title") || span_is(r, name, "desc") || span_is(r, name, "metadata"))
        {
            continue;
        }
        static const char *const shapes[] = {"path", "rect",     "circle",  "ellipse",
                                             "line", "polyline", "polygon", NULL};
        bool known = false;
        for (size_t s = 0; shapes[s]; ++s)
        {
            known = known || span_is(r, name, shapes[s]);
        }
        if (!known || shape != SIZE_MAX)
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[k].offset);
        }
        shape = k;
    }
    style st;
    if (shape == SIZE_MAX || !style_of(r, shape, &own, &st))
    {
        return r->result != LITRYN_OK ? false : refuse_at(r, LITRYN_SVG_UNSUPPORTED, n->offset);
    }
    if (st.clip != SIZE_MAX || st.hidden)
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[shape].offset);
    }
    outline o = {.fold = multiply(own.has_transform ? own.transform : identity,
                                  st.has_transform ? st.transform : identity)};
    *first = r->segment_count;
    if (!shape_outline(r, shape, &o))
    {
        return false;
    }
    *count = r->segment_count - *first;
    *even_odd = st.clip_even_odd;
    if (!*count)
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[shape].offset);
    }
    return true;
}

/* An element this refuses wherever it stands, by its name. */
static bool refused_element(reader *r, size_t at)
{
    const node *n = &r->nodes[at];
    if (!n->svg)
    {
        return true;
    }

    static const struct
    {
        const char *name;
        litryn_svg_refusal why;
    } refused[] = {{"script", LITRYN_SVG_SCRIPT},
                   {"handler", LITRYN_SVG_SCRIPT},
                   {"foreignObject", LITRYN_SVG_EMBED},
                   {"image", LITRYN_SVG_EMBED},
                   {"iframe", LITRYN_SVG_EMBED},
                   {"video", LITRYN_SVG_EMBED},
                   {"audio", LITRYN_SVG_EMBED},
                   {"canvas", LITRYN_SVG_EMBED},
                   {"filter", LITRYN_SVG_EFFECT},
                   {"mask", LITRYN_SVG_EFFECT},
                   {"style", LITRYN_SVG_STYLE},
                   {"animate", LITRYN_SVG_ANIMATION},
                   {"animateMotion", LITRYN_SVG_ANIMATION},
                   {"animateTransform", LITRYN_SVG_ANIMATION},
                   {"animateColor", LITRYN_SVG_ANIMATION},
                   {"set", LITRYN_SVG_ANIMATION},
                   {"discard", LITRYN_SVG_ANIMATION},
                   {"text", LITRYN_SVG_TEXT},
                   {"tspan", LITRYN_SVG_TEXT},
                   {"textPath", LITRYN_SVG_TEXT},
                   {"tref", LITRYN_SVG_TEXT}};

    for (size_t k = 0; k < sizeof(refused) / sizeof(refused[0]); ++k)
    {
        if (span_is(r, n->local, refused[k].name))
        {
            return refuse_at(r, refused[k].why, n->offset);
        }
    }
    if (n->local.length > 2 && !memcmp(r->bytes + n->local.start, "fe", 2) &&
        r->bytes[n->local.start + 2] >= 'A' && r->bytes[n->local.start + 2] <= 'Z')
    {
        return refuse_at(r, LITRYN_SVG_EFFECT, n->offset);
    }
    /* References outside the file, on any element. */
    const attribute *h = href_of(r, at);
    if (h)
    {
        if (!decode(r, h, r->value))
        {
            return false;
        }
        if (r->value[0] != '#')
        {
            return refuse_at(r, LITRYN_SVG_REFERENCE, h->name.start);
        }
    }
    return true;
}

static bool paint_shape(reader *r, size_t at, const style *st)
{
    const size_t where = r->nodes[at].offset;
    outline o = {.fold = identity};
    const size_t first = r->segment_count;
    if (!shape_outline(r, at, &o))
    {
        return false;
    }
    const size_t count = r->segment_count - first;
    if (!count || (count == 1 && r->segments[first].verb == LITRYN_PATH_MOVE))
    {
        return true; /* Paints nothing. */
    }
    const bool is_line =
        span_is(r, r->nodes[at].local, "line") || span_is(r, r->nodes[at].local, "polyline");
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        const paint *p = pass ? &st->stroke : &st->fill;
        const double opacity = pass ? st->stroke_opacity : st->fill_opacity;
        /* A stroke thinner than a billionth, which paint writes as zero, is not drawn. */
        if (p->kind == PAINT_NONE || opacity == 0 || (pass && st->width < 1e-9) ||
            (!pass && span_is(r, r->nodes[at].local, "line")))
        {
            continue;
        }
        (void)is_line;
        litryn_svg_item item = {.kind = pass ? LITRYN_SVG_STROKE : LITRYN_SVG_FILL,
                                .offset = where,
                                .first = first,
                                .count = count,
                                .even_odd = st->even_odd,
                                .cap = st->cap,
                                .join = st->join,
                                .dash_count = pass ? st->dash_count : 0};
        if (p->kind == PAINT_CURRENT)
        {
            memcpy(item.rgb, st->color, 3);
        }
        else if (p->kind == PAINT_COLOUR)
        {
            memcpy(item.rgb, p->rgb, 3);
        }
        else
        {
            if (pass)
            {
                return refuse_at(r, LITRYN_SVG_UNSUPPORTED, where); /* A gradient stroke. */
            }
            if (!o.boxed)
            {
                continue;
            }
            bool none = false;
            if (!gradient_fill(r, p->gradient, o.box, &item, &none))
            {
                return false;
            }
            if (none)
            {
                continue;
            }
        }
        if (pass)
        {
            if (!fixed(r, st->width, &item.width, where) ||
                !fixed(r, st->miter, &item.miter, where))
            {
                return false;
            }
            for (unsigned k = 0; k < st->dash_count; ++k)
            {
                if (!fixed(r, st->dash[k], &item.dash[k], where))
                {
                    return false;
                }
            }
        }
        const bool scoped = opacity < 1;
        if (scoped && !open_scope(r, identity, opacity, 0, 0, false, where))
        {
            return false;
        }
        if (!add_item(r, item) || (scoped && !close_scope(r, where)))
        {
            return false;
        }
    }
    return true;
}

static bool draw(reader *r, size_t at, const style *parent, unsigned depth)
{
    const node *n = &r->nodes[at];
    if (!n->svg)
    {
        return true; /* Another namespace's element draws nothing. */
    }
    if (!refused_element(r, at))
    {
        return false;
    }
    const span name = n->local;
    if (span_is(r, name, "defs") || span_is(r, name, "title") || span_is(r, name, "desc") ||
        span_is(r, name, "metadata") || span_is(r, name, "linearGradient") ||
        span_is(r, name, "radialGradient") || span_is(r, name, "clipPath") ||
        span_is(r, name, "stop"))
    {
        return true; /* Drawn only where something refers to it. */
    }
    static const char *const shapes[] = {"path",     "rect",    "circle", "ellipse", "line",
                                         "polyline", "polygon", "g",      NULL};
    bool known = false;
    for (size_t k = 0; shapes[k]; ++k)
    {
        known = known || span_is(r, name, shapes[k]);
    }
    if (!known)
    {
        return refuse_at(r, LITRYN_SVG_UNSUPPORTED, n->offset);
    }
    style st;
    if (!style_of(r, at, parent, &st))
    {
        return false;
    }
    if (st.hidden || st.opacity == 0)
    {
        return true;
    }
    const matrix m = st.has_transform ? st.transform : identity;
    if (m.a * m.d - m.b * m.c == 0)
    {
        return true; /* A singular transform draws nothing. */
    }
    size_t clip_first = 0;
    size_t clip_count = 0;
    bool clip_even_odd = false;
    if (st.clip != SIZE_MAX && !clip_outline(r, st.clip, &clip_first, &clip_count, &clip_even_odd))
    {
        return false;
    }
    const bool scoped = !is_identity(m) || st.opacity < 1 || clip_count;
    if (scoped && !open_scope(r, m, st.opacity, clip_first, clip_count, clip_even_odd, n->offset))
    {
        return false;
    }
    bool ok = true;
    if (span_is(r, name, "g"))
    {
        for (size_t c = n->first_child; ok && c != SIZE_MAX; c = r->nodes[c].next)
        {
            ok = draw(r, c, &st, depth + 1);
        }
    }
    else
    {
        for (size_t c = n->first_child; ok && c != SIZE_MAX; c = r->nodes[c].next)
        {
            /* A shape's own children: descriptions, or what it refuses. */
            ok = !r->nodes[c].svg || refused_element(r, c);
            const span inner = r->nodes[c].local;
            if (ok && r->nodes[c].svg && !span_is(r, inner, "title") &&
                !span_is(r, inner, "desc") && !span_is(r, inner, "metadata"))
            {
                ok = refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[c].offset);
            }
        }
        ok = ok && paint_shape(r, at, &st);
    }
    return ok && (!scoped || close_scope(r, n->offset));
}

/* ---- The document --------------------------------------------------------------------------- */

/* A root's width or height: an absolute length in px, exactly, as a decimal over `unit`; absent
 * or a percentage is none. */
typedef struct extent
{
    bool given;
    double px;
    uint64_t numerator, denominator; /* Inches. */
} extent;

static uint64_t gcd(uint64_t a, uint64_t b)
{
    while (b)
    {
        const uint64_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* a * b / c, reduced, or false past 64 bits. */
static bool ratio(uint64_t an, uint64_t ad, uint64_t bn, uint64_t bd, uint64_t *on, uint64_t *od)
{
    const uint64_t g1 = gcd(an, bd) ? gcd(an, bd) : 1;
    const uint64_t g2 = gcd(bn, ad) ? gcd(bn, ad) : 1;
    an /= g1;
    bd /= g1;
    bn /= g2;
    ad /= g2;
    if ((an && bn > UINT64_MAX / an) || (ad && bd > UINT64_MAX / ad))
    {
        return false;
    }
    *on = an * bn;
    *od = ad * bd;
    const uint64_t g = gcd(*on, *od) ? gcd(*on, *od) : 1;
    *on /= g;
    *od /= g;
    return *od != 0;
}

static bool exact_decimal(decimal d, uint64_t *numerator, uint64_t *denominator)
{
    if (!d.exact || d.negative || d.exponent > 6 || d.exponent < -12)
    {
        return false;
    }
    *numerator = d.mantissa;
    *denominator = 1;
    for (int k = 0; k < d.exponent; ++k)
    {
        if (*numerator > UINT64_MAX / 10)
        {
            return false;
        }
        *numerator *= 10;
    }
    for (int k = 0; k > d.exponent; --k)
    {
        *denominator *= 10;
    }
    return true;
}

static bool root_extent(reader *r, size_t root, const char *name, extent *out)
{
    *out = (extent){0};
    const attribute *a = find(r, root, name);
    if (!a)
    {
        return true;
    }
    if (!decode(r, a, r->value))
    {
        return false;
    }
    const char *s = trimmed(r->value);
    decimal d;
    if (!number(&s, &d))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, a->name.start);
    }
    if (!strcmp(s, "%"))
    {
        return true; /* Of a viewport this file does not have. */
    }

    static const struct
    {
        const char *unit;
        uint64_t numerator, denominator; /* Inches per unit. */
    } units[] = {{"", 1, 96},  {"px", 1, 96},   {"pt", 1, 72}, {"pc", 1, 6},
                 {"in", 1, 1}, {"cm", 50, 127}, {"mm", 5, 127}};

    size_t unit = SIZE_MAX;
    for (size_t k = 0; k < sizeof(units) / sizeof(units[0]); ++k)
    {
        if (!strcmp(s, units[k].unit))
        {
            unit = k;
        }
    }
    if (unit == SIZE_MAX)
    {
        return refuse_at(
            r, !strcmp(s, "em") || !strcmp(s, "ex") ? LITRYN_SVG_UNSUPPORTED : LITRYN_SVG_MALFORMED,
            a->name.start);
    }
    uint64_t n;
    uint64_t q;
    if (d.negative || d.value <= 0)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, a->name.start);
    }
    if (!exact_decimal(d, &n, &q) || !ratio(n, q, units[unit].numerator, units[unit].denominator,
                                            &out->numerator, &out->denominator))
    {
        return refuse_at(r, LITRYN_SVG_BOUND, a->name.start);
    }
    const double per_px[7] = {1, 1, 96.0 / 72, 16, 96, 96 / 2.54, 96 / 25.4};
    out->px = d.value * per_px[unit];
    if (out->px > SVG_COORDINATE)
    {
        return refuse_at(r, LITRYN_SVG_BOUND, a->name.start);
    }
    out->given = true;
    return true;
}

static bool document(reader *r)
{
    size_t at = 0;
    if (r->count >= 3 && !memcmp(r->bytes, "\xEF\xBB\xBF", 3))
    {
        at = 3;
    }
    if (!valid_utf8(r->bytes + at, r->count - at))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, 0);
    }
    if (!misc(r, &at, true))
    {
        return false;
    }
    if (at >= r->count || r->bytes[at] != '<')
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    size_t root;
    if (!element(r, &at, SIZE_MAX, 0, &root) || !misc(r, &at, false))
    {
        return false;
    }
    if (at != r->count)
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, at);
    }
    if (!namespaces(r))
    {
        return false;
    }
    const node *n = &r->nodes[root];
    if (!n->svg || !span_is(r, n->local, "svg"))
    {
        return refuse_at(r, LITRYN_SVG_MALFORMED, n->offset);
    }
    /* What is refused wherever it stands, anywhere in the file. */
    for (size_t i = 0; i < r->node_count; ++i)
    {
        if (!refused_element(r, i))
        {
            return false;
        }
        if (i != root && r->nodes[i].svg && span_is(r, r->nodes[i].local, "svg"))
        {
            return refuse_at(r, LITRYN_SVG_UNSUPPORTED, r->nodes[i].offset);
        }
        for (size_t k = 0; k < r->nodes[i].attribute_count; ++k)
        {
            const attribute *a = &r->attributes[r->nodes[i].attributes + k];
            if (a->space == 0 && a->name.length > 2 && !memcmp(r->bytes + a->name.start, "on", 2))
            {
                return refuse_at(r, LITRYN_SVG_SCRIPT, a->name.start);
            }
        }
    }
    return true;
}

/* The root's viewport: natural size and the map onto the unit square. */
static bool viewport(reader *r, size_t root, litryn_svg_drawing *out)
{
    extent w;
    extent h;
    if (!root_extent(r, root, "width", &w) || !root_extent(r, root, "height", &h))
    {
        return false;
    }
    const attribute *vb = find(r, root, "viewBox");
    double box[4] = {0, 0, 0, 0};
    decimal exact[4];
    if (vb)
    {
        if (!decode(r, vb, r->value))
        {
            return false;
        }
        const char *s = r->value;
        skip_separators(&s, false);
        for (size_t k = 0; k < 4; ++k)
        {
            if (!number(&s, &exact[k]))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, vb->name.start);
            }
            box[k] = exact[k].value;
            skip_separators(&s, true);
        }
        if (*s || box[2] <= 0 || box[3] <= 0)
        {
            return refuse_at(r, LITRYN_SVG_MALFORMED, vb->name.start);
        }
        for (size_t k = 0; k < 4; ++k)
        {
            if (magnitude(box[k]) > SVG_COORDINATE)
            {
                return refuse_at(r, LITRYN_SVG_BOUND, vb->name.start);
            }
        }
    }
    /* The natural size: width and height as written; one missing follows the viewBox's aspect;
     * both missing are the viewBox's in px. */
    if (!w.given || !h.given)
    {
        if (!vb)
        {
            return refuse_at(r, LITRYN_SVG_SIZE, r->nodes[root].offset);
        }
        uint64_t vw;
        uint64_t vwd;
        uint64_t vh;
        uint64_t vhd;
        if (!exact_decimal(exact[2], &vw, &vwd) || !exact_decimal(exact[3], &vh, &vhd))
        {
            return refuse_at(r, LITRYN_SVG_BOUND, vb->name.start);
        }
        bool ok = true;
        if (!w.given && !h.given)
        {
            ok = ratio(vw, vwd, 1, 96, &w.numerator, &w.denominator) &&
                 ratio(vh, vhd, 1, 96, &h.numerator, &h.denominator);
            w.px = box[2];
            h.px = box[3];
        }
        else if (!w.given)
        {
            uint64_t an;
            uint64_t ad;
            ok = ratio(vw, vwd, vhd, vh, &an, &ad) &&
                 ratio(h.numerator, h.denominator, an, ad, &w.numerator, &w.denominator);
            w.px = h.px * box[2] / box[3];
        }
        else
        {
            uint64_t an;
            uint64_t ad;
            ok = ratio(vh, vhd, vwd, vw, &an, &ad) &&
                 ratio(w.numerator, w.denominator, an, ad, &h.numerator, &h.denominator);
            h.px = w.px * box[3] / box[2];
        }
        if (!ok || !w.numerator || !h.numerator)
        {
            return refuse_at(r, LITRYN_SVG_BOUND, vb->name.start);
        }
    }
    out->width_numerator = w.numerator;
    out->width_denominator = w.denominator;
    out->height_numerator = h.numerator;
    out->height_denominator = h.denominator;
    /* The viewBox into the viewport (px), as preserveAspectRatio says, then the viewport onto
     * the unit square. */
    matrix m = identity;
    if (vb)
    {
        double sx = w.px / box[2];
        double sy = h.px / box[3];
        int align_x = 1;
        int align_y = 1;
        bool none = false;
        bool slice = false;
        const attribute *par = find(r, root, "preserveAspectRatio");
        if (par)
        {
            if (!decode(r, par, r->value))
            {
                return false;
            }
            const char *s = trimmed(r->value);
            static const char *const aligns[] = {"xMinYMin", "xMidYMin", "xMaxYMin",
                                                 "xMinYMid", "xMidYMid", "xMaxYMid",
                                                 "xMinYMax", "xMidYMax", "xMaxYMax"};
            size_t which = SIZE_MAX;
            if (!strncmp(s, "none", 4))
            {
                none = true;
                s += 4;
            }
            for (size_t k = 0; !none && k < 9; ++k)
            {
                if (!strncmp(s, aligns[k], 8))
                {
                    which = k;
                    s += 8;
                }
            }
            if (!none && which == SIZE_MAX)
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, par->name.start);
            }
            if (which != SIZE_MAX)
            {
                align_x = (int)(which % 3);
                align_y = (int)(which / 3);
            }
            while (*s == ' ')
            {
                ++s;
            }
            if (!strcmp(s, "slice"))
            {
                slice = true;
            }
            else if (*s && strcmp(s, "meet"))
            {
                return refuse_at(r, LITRYN_SVG_MALFORMED, par->name.start);
            }
        }
        double tx = 0;
        double ty = 0;
        if (!none)
        {
            const double s = slice ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
            tx = (w.px - box[2] * s) * align_x / 2;
            ty = (h.px - box[3] * s) * align_y / 2;
            sx = sy = s;
        }
        m = (matrix){sx, 0, 0, sy, tx - box[0] * sx, ty - box[1] * sy};
    }
    /* Pixels per user unit within a ten-thousandth of a hundredth and ten thousand: the map
     * from user units to the page stays within what paint writes. */
    for (size_t k = 0; k < 4; ++k)
    {
        const double scale = magnitude(k == 0 ? m.a : k == 1 ? m.b : k == 2 ? m.c : m.d);
        if ((k == 0 || k == 3) && (scale < 1e-5 || scale > 1e4))
        {
            return refuse_at(r, LITRYN_SVG_BOUND, vb ? vb->name.start : r->nodes[root].offset);
        }
    }
    m = multiply((matrix){1 / w.px, 0, 0, 1 / h.px, 0, 0}, m);
    const double values[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
    memcpy(out->viewport, values, sizeof(values));
    return true;
}

litryn_result litryn_svg_placement(const litryn_svg_drawing *drawing, const int64_t image[4],
                                   litryn_affine *out)
{
    if (!drawing || !image || !out || image[2] <= image[0] || image[3] <= image[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const double iw = (double)(image[2] - image[0]) / 4294967296.0;
    const double ih = (double)(image[3] - image[1]) / 4294967296.0;
    const double ix = (double)image[0] / 4294967296.0;
    const double iy = (double)image[1] / 4294967296.0;
    const double *v = drawing->viewport;
    const double values[6] = {iw * v[0], ih * v[1],      iw * v[2],
                              ih * v[3], iw * v[4] + ix, ih * v[5] + iy};
    int64_t *slots[6] = {&out->a, &out->b, &out->c, &out->d, &out->e, &out->f};
    for (size_t k = 0; k < 6; ++k)
    {
        const double scaled = values[k] * 4294967296.0;
        if (!(scaled > -9.2e18 && scaled < 9.2e18))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *slots[k] = (int64_t)(scaled < 0 ? scaled - 0.5 : scaled + 0.5);
    }
    return LITRYN_OK;
}

bool litryn_svg_signature(const unsigned char *bytes, size_t count)
{
    size_t at = count >= 3 && !memcmp(bytes, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (at < count && is_space(bytes[at]))
    {
        ++at;
    }
    return bytes && at < count && bytes[at] == '<';
}

void litryn_svg_release(litryn_allocator allocator, litryn_svg_drawing *drawing)
{
    if (!drawing)
    {
        return;
    }
    if (drawing->owned_items)
    {
        litryn_deallocate(allocator, drawing->owned_items,
                          drawing->item_capacity * sizeof(litryn_svg_item), _Alignof(max_align_t));
    }
    if (drawing->owned_segments)
    {
        litryn_deallocate(allocator, drawing->owned_segments,
                          drawing->segment_capacity * sizeof(litryn_path_segment),
                          _Alignof(max_align_t));
    }
    *drawing = (litryn_svg_drawing){.refused_at = SIZE_MAX};
}

litryn_result litryn_svg_read(litryn_allocator allocator, const unsigned char *bytes, size_t count,
                              size_t memory_bytes, size_t item_limit, bool keep,
                              litryn_svg_drawing *out, litryn_svg_refusal *why)
{
    if (!litryn_allocator_is_valid(allocator) || !bytes || !out || !why)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_svg_drawing){.refused_at = SIZE_MAX};
    *why = LITRYN_SVG_ADMITTED;
    reader *r = NULL;
    if (memory_bytes < sizeof(reader))
    {
        *why = LITRYN_SVG_BOUND;
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result made = litryn_allocate(allocator, sizeof(reader), _Alignof(reader), (void **)&r);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *r = (reader){.allocator = allocator,
                  .bytes = bytes,
                  .count = count,
                  .budget = memory_bytes,
                  .live = sizeof(reader),
                  .peak = sizeof(reader),
                  .refused_at = SIZE_MAX,
                  .item_limit = item_limit};
    if (document(r) && viewport(r, 0, out))
    {
        /* The root's own style is the initial one: black fill, no stroke, 1 wide, miter 4. */
        style initial = {.fill = {.kind = PAINT_COLOUR},
                         .stroke = {.kind = PAINT_NONE},
                         .fill_opacity = 1,
                         .stroke_opacity = 1,
                         .width = 1,
                         .miter = 4,
                         .opacity = 1,
                         .clip = SIZE_MAX};
        style root;
        if (style_of(r, 0, &initial, &root))
        {
            const matrix m = root.has_transform ? root.transform : identity;
            size_t clip_first = 0;
            size_t clip_count = 0;
            bool clip_even_odd = false;
            bool ok = root.clip == SIZE_MAX ||
                      clip_outline(r, root.clip, &clip_first, &clip_count, &clip_even_odd);
            const bool scoped = ok && (!is_identity(m) || root.opacity < 1 || clip_count);
            ok = ok && (!scoped || open_scope(r, m, root.opacity, clip_first, clip_count,
                                              clip_even_odd, r->nodes[0].offset));
            for (size_t c = r->nodes[0].first_child; ok && c != SIZE_MAX; c = r->nodes[c].next)
            {
                ok = !root.hidden && root.opacity > 0 ? draw(r, c, &root, 1) : true;
            }
            if (ok && scoped)
            {
                (void)close_scope(r, r->nodes[0].offset);
            }
        }
    }
    drop(r, r->nodes, r->node_capacity * sizeof(node));
    drop(r, r->attributes, r->attribute_capacity * sizeof(attribute));
    const size_t peak = r->peak;
    const litryn_result result = r->result;
    if (result == LITRYN_OK && keep)
    {
        out->owned_items = r->items;
        out->item_capacity = r->item_capacity;
        out->owned_segments = r->segments;
        out->segment_capacity = r->segment_capacity;
        out->items = r->items;
        out->item_count = r->item_count;
        out->segments = r->segments;
        out->segment_count = r->segment_count;
    }
    else
    {
        drop(r, r->items, r->item_capacity * sizeof(litryn_svg_item));
        drop(r, r->segments, r->segment_capacity * sizeof(litryn_path_segment));
    }
    out->peak_bytes = peak;
    if (result != LITRYN_OK)
    {
        out->refused_at = r->refused_at;
        *why = result == LITRYN_ERROR_OUT_OF_MEMORY ? LITRYN_SVG_ADMITTED : r->why;
        const size_t at = out->refused_at;
        litryn_svg_release(allocator, out);
        out->refused_at = at;
        out->peak_bytes = peak;
    }
    litryn_deallocate(allocator, r, sizeof(reader), _Alignof(reader));
    return result;
}
