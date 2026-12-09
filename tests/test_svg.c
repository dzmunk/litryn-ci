#include "svg.h"
#include "svg_fixtures.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The placed-SVG reader (svg.h): the fixtures of tests/svg (every shape and path command,
 * transforms, gradients, clips, the viewport, exporters' shapes), every refusal and each parser's
 * traps on documents written here, the memory bound, every allocation failure, and seeded random
 * corruptions of the files and of path data, transforms and styles, none of which may read
 * outside its bytes (sanitizer builds) or leak. */

#define MEMORY ((size_t)32 << 20)
#define Q(v) ((int64_t)((v) * 4294967296.0))

static const svg_fixture *fixture(const char *name)
{
    for (size_t i = 0; i < sizeof(svg_fixtures) / sizeof(svg_fixtures[0]); ++i)
    {
        if (!strcmp(svg_fixtures[i].name, name))
        {
            return &svg_fixtures[i];
        }
    }
    CHECK(false);
    return NULL;
}

/* Reads with and without keeping the drawing, which agree; nothing stays allocated. */
static litryn_svg_refusal outcome(const unsigned char *bytes, size_t count, size_t memory)
{
    litryn_svg_refusal first = LITRYN_SVG_ADMITTED;
    for (unsigned keep = 0; keep < 2; ++keep)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        litryn_svg_drawing d;
        litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
        const litryn_result r =
            litryn_svg_read(a, bytes, count, memory, LITRYN_SVG_ITEMS, keep, &d, &why);
        if (r == LITRYN_OK)
        {
            CHECK(why == LITRYN_SVG_ADMITTED && d.peak_bytes <= memory);
            CHECK(d.width_numerator && d.width_denominator && d.height_numerator &&
                  d.height_denominator);
            CHECK(keep || (!d.items && !d.segments));
            /* Scopes balance; every item's outline lies in the segments, starting with a move. */
            int depth = 0;
            for (size_t k = 0; k < d.item_count; ++k)
            {
                const litryn_svg_item *it = &d.items[k];
                depth += it->kind == LITRYN_SVG_OPEN;
                depth -= it->kind == LITRYN_SVG_CLOSE;
                CHECK(depth >= 0);
                if (it->kind == LITRYN_SVG_FILL || it->kind == LITRYN_SVG_STROKE)
                {
                    CHECK(it->count && it->first + it->count <= d.segment_count);
                    CHECK(d.segments[it->first].verb == LITRYN_PATH_MOVE);
                    CHECK(it->gradient.count == 0 ||
                          (it->gradient.count >= 2 && it->gradient.count <= LITRYN_SVG_STOPS));
                }
                if (it->kind == LITRYN_SVG_OPEN && it->clip_count)
                {
                    CHECK(it->clip_first + it->clip_count <= d.segment_count);
                }
                CHECK(it->dash_count % 2 == 0 && it->dash_count <= 2 * LITRYN_SVG_DASHES);
            }
            CHECK(depth == 0);
            litryn_svg_release(a, &d);
        }
        else
        {
            CHECK(why != LITRYN_SVG_ADMITTED);
            CHECK(r ==
                  (why == LITRYN_SVG_BOUND ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(!d.items && !d.segments);
        }
        CHECK(!state.live_count && !state.metadata_error);
        if (keep)
        {
            CHECK(why == first || (first == LITRYN_SVG_ADMITTED && why == LITRYN_SVG_BOUND));
            return why;
        }
        first = why;
    }
    return first;
}

static litryn_svg_refusal text(const char *svg)
{
    return outcome((const unsigned char *)svg, strlen(svg), MEMORY);
}

/* A drawing kept, read with the system allocator, for checking. */
static litryn_svg_drawing read_kept(const char *svg)
{
    litryn_svg_drawing d;
    litryn_svg_refusal why;
    CHECK(litryn_svg_read(litryn_allocator_system(), (const unsigned char *)svg, strlen(svg),
                          MEMORY, LITRYN_SVG_ITEMS, true, &d, &why) == LITRYN_OK);
    return d;
}

#define DOC(body) \
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"50\">" body "</svg>"

/* A drawing's records, every field paint reads, folded into one FNV-1a word: native and Wasm
 * runs hold the same, so every host derives the same records. */
static uint64_t fold(uint64_t h, int64_t v)
{
    for (unsigned k = 0; k < 8; ++k)
    {
        h = (h ^ (uint64_t)(((uint64_t)v >> (8 * k)) & 255u)) * UINT64_C(1099511628211);
    }
    return h;
}

static uint64_t records(const litryn_svg_drawing *d)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t k = 0; k < d->segment_count; ++k)
    {
        const litryn_path_segment *s = &d->segments[k];
        h = fold(h, s->verb);
        for (size_t i = 0; i < 3; ++i)
        {
            h = fold(fold(h, s->x[i]), s->y[i]);
        }
    }
    for (size_t k = 0; k < d->item_count; ++k)
    {
        const litryn_svg_item *it = &d->items[k];
        const int64_t fields[] = {it->kind,
                                  it->matrix.a,
                                  it->matrix.b,
                                  it->matrix.c,
                                  it->matrix.d,
                                  it->matrix.e,
                                  it->matrix.f,
                                  it->opacity,
                                  (int64_t)it->clip_first,
                                  (int64_t)it->clip_count,
                                  it->clip_even_odd,
                                  (int64_t)it->first,
                                  (int64_t)it->count,
                                  it->even_odd,
                                  it->rgb[0],
                                  it->rgb[1],
                                  it->rgb[2],
                                  it->gradient.count,
                                  it->gradient.radial,
                                  it->gradient.geometry[0],
                                  it->gradient.geometry[1],
                                  it->gradient.geometry[2],
                                  it->gradient.geometry[3],
                                  it->width,
                                  it->miter,
                                  it->cap,
                                  it->join,
                                  it->dash_count};
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
        {
            h = fold(h, fields[i]);
        }
        for (unsigned i = 0; i < it->dash_count; ++i)
        {
            h = fold(h, it->dash[i]);
        }
    }
    for (size_t k = 0; k < 6; ++k)
    {
        h = fold(h, (int64_t)(d->viewport[k] * 4294967296.0));
    }
    return h;
}

static void fixtures(void)
{
    static const struct
    {
        const char *name;
        uint64_t w[2], h[2];
        size_t items;
        uint64_t records; /* records() of its drawing */
    } expected[] = {{"shapes.svg", {600, 127}, {400, 127}, 22, UINT64_C(0x36b8a40da66ee2aa)},
                    {"gradients.svg", {5, 3}, {5, 6}, 7, UINT64_C(0x4f53334e902452e1)},
                    {"clip.svg", {1, 1}, {1, 1}, 7, UINT64_C(0x6c989957e4da3d9e)},
                    {"aspect.svg", {5, 8}, {5, 8}, 3, UINT64_C(0x07e75954eba2df46)},
                    {"inkscape.svg", {250, 127}, {150, 127}, 3, UINT64_C(0xd11c4932e265d183)},
                    {"figma.svg", {2, 3}, {1, 2}, 5, UINT64_C(0xbae6792bbd48ee68)}};

    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i)
    {
        const svg_fixture *f = fixture(expected[i].name);
        CHECK(outcome(f->bytes, f->size, MEMORY) == LITRYN_SVG_ADMITTED);
        litryn_svg_drawing d;
        litryn_svg_refusal why;
        CHECK(litryn_svg_read(litryn_allocator_system(), f->bytes, f->size, MEMORY,
                              LITRYN_SVG_ITEMS, true, &d, &why) == LITRYN_OK);
        CHECK(d.width_numerator == expected[i].w[0] && d.width_denominator == expected[i].w[1] &&
              d.height_numerator == expected[i].h[0] && d.height_denominator == expected[i].h[1]);
        CHECK(d.item_count == expected[i].items);
        CHECK(records(&d) == expected[i].records);
        litryn_svg_release(litryn_allocator_system(), &d);
    }
    /* The aspect fixture: a 40 by 20 viewBox sliced into 60 by 60 at its left: scale 3, the
     * viewBox's left edge at the viewport's, its middle row centred. */
    const svg_fixture *f = fixture("aspect.svg");
    litryn_svg_drawing d;
    litryn_svg_refusal why;
    CHECK(litryn_svg_read(litryn_allocator_system(), f->bytes, f->size, MEMORY, LITRYN_SVG_ITEMS,
                          false, &d, &why) == LITRYN_OK);
    CHECK(d.viewport[0] == 3.0 / 60 && d.viewport[3] == 3.0 / 60 && d.viewport[4] == 0.5 &&
          d.viewport[5] == 0.5);
}

static void sizes(void)
{
    static const struct
    {
        const char *attributes;
        uint64_t w[2], h[2];
    } cases[] = {
        {"width=\"96\" height=\"48px\"", {1, 1}, {1, 2}},
        {"width=\"72pt\" height=\"6pc\"", {1, 1}, {1, 1}},
        {"width=\"2.54cm\" height=\"25.4mm\"", {1, 1}, {1, 1}},
        {"width=\"1in\" viewBox=\"0 0 200 100\"", {1, 1}, {1, 2}},
        {"height=\"1in\" viewBox=\"0 0 200 100\"", {2, 1}, {1, 1}},
        {"viewBox=\"0 0 192 48\"", {2, 1}, {1, 2}},
        {"width=\"100%\" height=\"100%\" viewBox=\"0 0 48 96\"", {1, 2}, {1, 1}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char svg[256];
        snprintf(svg, sizeof(svg), "<svg xmlns=\"http://www.w3.org/2000/svg\" %s/>",
                 cases[i].attributes);
        const litryn_svg_drawing d = read_kept(svg);
        CHECK(d.width_numerator == cases[i].w[0] && d.width_denominator == cases[i].w[1]);
        CHECK(d.height_numerator == cases[i].h[0] && d.height_denominator == cases[i].h[1]);
    }
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\"/>") == LITRYN_SVG_SIZE);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\"/>") == LITRYN_SVG_SIZE);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"50%\" height=\"9\"/>") ==
          LITRYN_SVG_SIZE);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2em\" height=\"9\"/>") ==
          LITRYN_SVG_UNSUPPORTED);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"-2\" height=\"9\"/>") ==
          LITRYN_SVG_MALFORMED);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 0 9\"/>") ==
          LITRYN_SVG_MALFORMED);
}

/* The last segment's end, in user units. */
static void ends_at(const litryn_svg_drawing *d, int64_t x, int64_t y)
{
    const litryn_path_segment *s = &d->segments[d->segment_count - 1];
    const size_t k = s->verb == LITRYN_PATH_CUBIC ? 2 : s->verb == LITRYN_PATH_QUAD ? 1 : 0;
    CHECK(s->x[k] == x && s->y[k] == y);
}

static void parsers(void)
{
    /* Numbers: a sign starts another, a second point too, exponents scale. */
    litryn_svg_drawing d = read_kept(DOC("<path d=\"M0,0L10-5 1.5.5 1e1-2E-1\"/>"));
    CHECK(d.segment_count == 4 && d.segments[1].x[0] == Q(10) && d.segments[1].y[0] == Q(-5) &&
          d.segments[2].x[0] == Q(1.5) && d.segments[2].y[0] == Q(0.5) &&
          d.segments[3].x[0] == Q(10) && d.segments[3].y[0] == Q(-0.2));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Implicit lines after a move, relative and absolute; H and V. */
    d = read_kept(DOC("<path d=\"m10 10 5 5 5 0H40V30h-5v-5z\"/>"));
    CHECK(d.segment_count == 8 && d.segments[2].x[0] == Q(20) && d.segments[2].y[0] == Q(15) &&
          d.segments[3].x[0] == Q(40) && d.segments[4].y[0] == Q(30) &&
          d.segments[7].verb == LITRYN_PATH_CLOSE);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* S after a non-curve reflects nothing; T likewise. */
    d = read_kept(DOC("<path d=\"M0 0L10 0S20 10 30 0\"/>"));
    CHECK(d.segments[2].verb == LITRYN_PATH_CUBIC && d.segments[2].x[0] == Q(10) &&
          d.segments[2].y[0] == 0);
    litryn_svg_release(litryn_allocator_system(), &d);
    d = read_kept(DOC("<path d=\"M0 0Q5 10 10 0T20 0\"/>"));
    CHECK(d.segments[2].verb == LITRYN_PATH_QUAD && d.segments[2].x[0] == Q(15) &&
          d.segments[2].y[0] == Q(-10));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Arcs: flags run together; each arc ends exactly where it was asked to; radii too small
     * grow; a zero radius is a line. */
    d = read_kept(DOC("<path d=\"M10 10a5 5 0 0110 0\"/>"));
    ends_at(&d, Q(20), Q(10));
    CHECK(d.segment_count == 3); /* Half a circle: two pieces. */
    litryn_svg_release(litryn_allocator_system(), &d);
    d = read_kept(DOC("<path d=\"M0 0A1 1 0 1 0 30 20\"/>"));
    ends_at(&d, Q(30), Q(20));
    litryn_svg_release(litryn_allocator_system(), &d);
    d = read_kept(DOC("<path d=\"M0 0A0 4 0 0 1 8 8\"/>"));
    CHECK(d.segment_count == 2 && d.segments[1].verb == LITRYN_PATH_LINE);
    litryn_svg_release(litryn_allocator_system(), &d);
    d = read_kept(DOC("<path d=\"M0 0a10 6 33.5 1 1 1 1\"/>"));
    ends_at(&d, Q(1), Q(1));
    CHECK(d.segment_count >= 4);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Malformed data. */
    CHECK(text(DOC("<path d=\"L0 0\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<path d=\"M0 0 L1\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<path d=\"M0 0 A1 1 0 2 0 3 3\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<path d=\"M0 0 X\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<path d=\"M0 0 L1e7 0\"/>")) == LITRYN_SVG_BOUND);
    /* A rect's radii: one gives the other, each at most half its side. */
    d = read_kept(DOC("<rect width=\"10\" height=\"4\" rx=\"9\"/>"));
    CHECK(d.segments[0].x[0] == Q(5) && d.segments[0].y[0] == 0); /* rx clamped to 5. */
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<rect width=\"-1\" height=\"4\"/>")) == LITRYN_SVG_MALFORMED);
    d = read_kept(DOC("<rect width=\"0\" height=\"4\"/><circle r=\"0\"/>"));
    CHECK(d.item_count == 0);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Transforms: a list, rotation about a point, skews; the scope holds the map. */
    d = read_kept(DOC("<g transform=\"translate(10,20) scale(2) rotate(90 1 1)\"><rect "
                      "width=\"1\" height=\"1\"/></g>"));
    CHECK(d.item_count == 3 && d.items[0].kind == LITRYN_SVG_OPEN);
    CHECK(d.items[0].matrix.a == 0 && d.items[0].matrix.b == Q(2) && d.items[0].matrix.c == Q(-2) &&
          d.items[0].matrix.d == 0 && d.items[0].matrix.e == Q(14) && d.items[0].matrix.f == Q(20));
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<g transform=\"rotate(1 2)\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<g transform=\"spin(3)\"/>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<g transform=\"skewX(90)\"/>")) == LITRYN_SVG_MALFORMED);
    /* Style: attributes, then the style attribute over them; inherit; currentColor; fill
     * defaults to black and stroke to none; opacity does not inherit. */
    d = read_kept(DOC("<g fill=\"red\" color=\"#0000ff\" opacity=\"0.5\"><rect fill=\"lime\" "
                      "style=\"fill: currentColor\" width=\"1\" height=\"1\"/><rect "
                      "fill=\"inherit\" width=\"1\" height=\"1\"/></g><rect width=\"1\" "
                      "height=\"1\"/>"));
    CHECK(d.item_count == 5 && d.items[0].kind == LITRYN_SVG_OPEN && d.items[0].opacity == Q(0.5));
    CHECK(d.items[1].rgb[2] == 255 && d.items[1].rgb[0] == 0);
    CHECK(d.items[2].rgb[0] == 255 && d.items[2].rgb[1] == 0);
    CHECK(d.items[4].kind == LITRYN_SVG_FILL && !d.items[4].rgb[0] && !d.items[4].rgb[1]);
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<g opacity=\"inherit\"/>")) == LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<rect fill=\"hsl(0,50%,50%)\" width=\"1\" height=\"1\"/>")) ==
          LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<rect fill=\"#ff000080\" width=\"1\" height=\"1\"/>")) ==
          LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<rect fill=\"#ggg\" width=\"1\" height=\"1\"/>")) == LITRYN_SVG_MALFORMED);
    /* Hidden and fully transparent elements draw nothing. */
    d = read_kept(DOC("<rect display=\"none\" width=\"1\" height=\"1\"/><g opacity=\"0\"><rect "
                      "width=\"1\" height=\"1\"/></g><rect fill-opacity=\"0\" width=\"1\" "
                      "height=\"1\"/>"));
    CHECK(d.item_count == 0);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Strokes: an odd dash list is doubled; a zero sum is solid; miter; caps and joins. */
    d = read_kept(DOC("<path d=\"M0 0h9\" stroke=\"#000\" stroke-dasharray=\"1,2,3\" "
                      "stroke-miterlimit=\"8\" stroke-linecap=\"square\" "
                      "stroke-linejoin=\"round\"/><path d=\"M0 0h9\" stroke=\"#000\" "
                      "stroke-dasharray=\"0 0\"/>"));
    CHECK(d.item_count == 4 && d.items[1].kind == LITRYN_SVG_STROKE && d.items[1].dash_count == 6 &&
          d.items[1].dash[3] == Q(1) && d.items[1].miter == Q(8) && d.items[1].cap == 2 &&
          d.items[1].join == 1);
    CHECK(d.items[3].dash_count == 0);
    litryn_svg_release(litryn_allocator_system(), &d);
}

static void xml(void)
{
    /* Accepted: a declaration, a BOM, comments, character data in descriptions, references, a
     * CDATA section, an element of SVG's namespace under a prefix, foreign elements ignored. */
    static const char ok[] =
        "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- a comment -->\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:s=\"http://www.w3.org/2000/svg\" "
        "xmlns:x=\"http://example.org/x\" width=\"10\" height=\"10\" x:any=\"1\" "
        "xml:space=\"preserve\"><title>A &amp; B &#x263A;</title><desc><![CDATA[<raw>]]></desc>"
        "<x:thing><x:inner/></x:thing><s:rect width=\"4\" height=\"4\" fill=\"&#35;f00\"/>"
        "</svg>\n";
    const litryn_svg_drawing d = read_kept(ok);
    CHECK(d.item_count == 1 && d.items[0].rgb[0] == 255);
    litryn_svg_drawing copy = d;
    litryn_svg_release(litryn_allocator_system(), &copy);

    static const struct
    {
        const char *svg;
        litryn_svg_refusal why;
    } cases[] = {
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"",
         LITRYN_SVG_MALFORMED},
        {"<!DOCTYPE svg><svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
        {"<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><svg "
         "xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" width=\"2\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\">&nbsp;</svg>",
         LITRYN_SVG_MALFORMED},
        {"<svg width=\"1\" height=\"1\"/>", LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"></g>",
         LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\">\xC3</svg>",
         LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"><g a=\"<\"/></svg>",
         LITRYN_SVG_MALFORMED},
        {"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"/><svg/>",
         LITRYN_SVG_MALFORMED},
        {"<?xml-stylesheet href=\"a.css\"?><svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" "
         "height=\"1\"/>",
         LITRYN_SVG_STYLE},
        {"<html xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(text(cases[i].svg) == cases[i].why);
    }
}

static void refusals(void)
{
    static const struct
    {
        const char *body;
        litryn_svg_refusal why;
    } cases[] = {
        {"<script>alert(1)</script>", LITRYN_SVG_SCRIPT},
        {"<rect onclick=\"x()\" width=\"1\" height=\"1\"/>", LITRYN_SVG_SCRIPT},
        {"<defs><g onload=\"x()\"/></defs>", LITRYN_SVG_SCRIPT},
        {"<image href=\"a.png\" width=\"1\" height=\"1\"/>", LITRYN_SVG_EMBED},
        {"<foreignObject width=\"1\" height=\"1\"/>", LITRYN_SVG_EMBED},
        {"<rect fill=\"url(other.svg#g)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_REFERENCE},
        {"<linearGradient id=\"g\" href=\"other.svg#h\"/>", LITRYN_SVG_REFERENCE},
        {"<filter id=\"f\"/>", LITRYN_SVG_EFFECT},
        {"<rect filter=\"url(#f)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_EFFECT},
        {"<mask id=\"m\"/>", LITRYN_SVG_EFFECT},
        {"<rect style=\"mask: url(#m)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_EFFECT},
        {"<defs><feGaussianBlur/></defs>", LITRYN_SVG_EFFECT},
        {"<style>rect{fill:red}</style>", LITRYN_SVG_STYLE},
        {"<rect style=\"fill: red !important\" width=\"1\" height=\"1\"/>", LITRYN_SVG_STYLE},
        {"<rect style=\"/* c */ fill: red\" width=\"1\" height=\"1\"/>", LITRYN_SVG_STYLE},
        {"<rect style=\"transform: rotate(3deg)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_STYLE},
        {"<rect width=\"1\" height=\"1\"><animate attributeName=\"x\"/></rect>",
         LITRYN_SVG_ANIMATION},
        {"<set attributeName=\"x\"/>", LITRYN_SVG_ANIMATION},
        {"<text>Hi</text>", LITRYN_SVG_TEXT},
        {"<g><tspan/></g>", LITRYN_SVG_TEXT},
        {"<use href=\"#a\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<symbol id=\"s\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" marker-end=\"url(#m)\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<pattern id=\"p\"/><rect fill=\"url(#p)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<svg width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<a><rect width=\"1\" height=\"1\"/></a>", LITRYN_SVG_UNSUPPORTED},
        {"<switch/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect visibility=\"hidden\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect paint-order=\"stroke\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect vector-effect=\"non-scaling-stroke\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-dashoffset=\"2\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-dasharray=\"1 0\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-linejoin=\"arcs\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect width=\"50%\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect width=\"2em\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect frobnicate=\"1\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path pathLength=\"10\" d=\"M0 0h1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\" spreadMethod=\"reflect\"><stop/><stop offset=\"1\"/>"
         "</linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<radialGradient id=\"g\" fx=\"0.2\"><stop/><stop offset=\"1\"/></radialGradient>"
         "<rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<radialGradient id=\"g\"><stop/><stop offset=\"1\"/></radialGradient>"
         "<rect fill=\"url(#g)\" width=\"2\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\"><stop/><stop offset=\"1\" stop-opacity=\"0.5\"/>"
         "</linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\"><stop/><stop/><stop/><stop/><stop/><stop/><stop/><stop/>"
         "<stop/></linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\"><stop/><stop offset=\"1\"/></linearGradient>"
         "<path d=\"M0 0h1\" stroke=\"url(#g)\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\" gradientUnits=\"userSpaceOnUse\" x2=\"50%\"><stop/>"
         "<stop offset=\"1\"/></linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<clipPath id=\"c\"><rect width=\"1\" height=\"1\"/><rect width=\"2\" height=\"2\"/>"
         "</clipPath><rect clip-path=\"url(#c)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<clipPath id=\"c\" clipPathUnits=\"objectBoundingBox\"><rect width=\"1\" height=\"1\"/>"
         "</clipPath><rect clip-path=\"url(#c)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<rect clip-path=\"url(#none)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_MALFORMED},
        {"<rect fill=\"url(#none)\" width=\"1\" height=\"1\"/>", LITRYN_SVG_MALFORMED},
        {"<rect fill=\"red\" fill-rule=\"sometimes\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
        {"<rect mix-blend-mode=\"multiply\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char svg[1024];
        snprintf(svg, sizeof(svg),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\">%s</svg>",
                 cases[i].body);
        const litryn_svg_refusal why = text(svg);
        if (why != cases[i].why)
        {
            fprintf(stderr, "case %zu: %d, expected %d: %s\n", i, (int)why, (int)cases[i].why,
                    cases[i].body);
        }
        CHECK(why == cases[i].why);
    }
    /* A missing paint server with a fallback paints the fallback. */
    const litryn_svg_drawing d = read_kept(DOC("<rect fill=\"url(#none) #123456\" width=\"1\" "
                                               "height=\"1\"/>"));
    CHECK(d.item_count == 1 && d.items[0].rgb[0] == 0x12 && d.items[0].rgb[2] == 0x56);
    litryn_svg_drawing copy = d;
    litryn_svg_release(litryn_allocator_system(), &copy);
}

static void bounds(void)
{
    /* Nesting past the XML bound, scopes past theirs, items past the drawing's. */
    static char svg[1 << 20];
    int n = snprintf(svg, sizeof(svg),
                     "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" "
                     "height=\"1\">");
    for (int k = 0; k < 70; ++k)
    {
        n += snprintf(svg + n, sizeof(svg) - (size_t)n, "<g>");
    }
    for (int k = 0; k < 70; ++k)
    {
        n += snprintf(svg + n, sizeof(svg) - (size_t)n, "</g>");
    }
    snprintf(svg + n, sizeof(svg) - (size_t)n, "</svg>");
    CHECK(text(svg) == LITRYN_SVG_BOUND);
    n = snprintf(svg, sizeof(svg),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" "
                 "height=\"1\">");
    for (int k = 0; k < 30; ++k)
    {
        n += snprintf(svg + n, sizeof(svg) - (size_t)n, "<g opacity=\"0.9\">");
    }
    n += snprintf(svg + n, sizeof(svg) - (size_t)n, "<rect width=\"1\" height=\"1\"/>");
    for (int k = 0; k < 30; ++k)
    {
        n += snprintf(svg + n, sizeof(svg) - (size_t)n, "</g>");
    }
    snprintf(svg + n, sizeof(svg) - (size_t)n, "</svg>");
    CHECK(text(svg) == LITRYN_SVG_BOUND);
    n = snprintf(svg, sizeof(svg),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" "
                 "height=\"1\">");
    for (int k = 0; k < (int)LITRYN_SVG_ITEMS + 1; ++k)
    {
        n += snprintf(svg + n, sizeof(svg) - (size_t)n, "<rect width=\"1\" height=\"1\"/>");
    }
    snprintf(svg + n, sizeof(svg) - (size_t)n, "</svg>");
    CHECK(text(svg) == LITRYN_SVG_BOUND);
    /* A viewBox of a thousandth and one of a million units read alike. */
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\" "
               "viewBox=\"0 0 0.001 0.001\"><rect width=\"0.0005\" height=\"0.0005\"/></svg>") ==
          LITRYN_SVG_ADMITTED);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96in\" height=\"96in\" "
               "viewBox=\"0 0 1000000 1000000\"><rect width=\"500000\" height=\"1\"/></svg>") ==
          LITRYN_SVG_ADMITTED);
    /* Past them, the scale from user units to pixels: refused rather than painted wrong. */
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\" "
               "viewBox=\"0 0 1000000 1000000\"/>") == LITRYN_SVG_BOUND);
    CHECK(text("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" height=\"1in\" "
               "viewBox=\"0 0 0.0000001 0.0000001\"/>") == LITRYN_SVG_BOUND);
    /* What paint would write as zero: a stroke too thin is not drawn, an opacity too small is
     * none, a dash too short is refused as a zero dash is. */
    litryn_svg_drawing thin = read_kept(DOC("<path d=\"M0 0h9\" fill=\"none\" stroke=\"red\" "
                                            "stroke-width=\"1e-10\"/><rect opacity=\"1e-10\" "
                                            "width=\"1\" height=\"1\"/>"));
    CHECK(thin.item_count == 0);
    litryn_svg_release(litryn_allocator_system(), &thin);
    CHECK(text(DOC("<path d=\"M0 0h9\" stroke=\"red\" stroke-dasharray=\"1e-10 1\"/>")) ==
          LITRYN_SVG_UNSUPPORTED);
    /* The memory bound: at the peak, and one byte under. */
    for (size_t i = 0; i < sizeof(svg_fixtures) / sizeof(svg_fixtures[0]); ++i)
    {
        const svg_fixture *f = &svg_fixtures[i];
        litryn_svg_drawing d;
        litryn_svg_refusal why;
        CHECK(litryn_svg_read(litryn_allocator_system(), f->bytes, f->size, MEMORY,
                              LITRYN_SVG_ITEMS, true, &d, &why) == LITRYN_OK);
        const size_t peak = d.peak_bytes;
        litryn_svg_release(litryn_allocator_system(), &d);
        CHECK(outcome(f->bytes, f->size, peak) == LITRYN_SVG_ADMITTED);
        CHECK(outcome(f->bytes, f->size, peak - 1) == LITRYN_SVG_BOUND);
        /* Every allocation failing in turn. */
        for (unsigned keep = 0; keep < 2; ++keep)
        {
            for (size_t fail = 1;; ++fail)
            {
                test_allocator_state failing = {.fail_on_attempt = fail};
                const litryn_allocator a = test_allocator_make(&failing);
                const litryn_result r =
                    litryn_svg_read(a, f->bytes, f->size, MEMORY, LITRYN_SVG_ITEMS, keep, &d, &why);
                if (r == LITRYN_OK)
                {
                    litryn_svg_release(a, &d);
                    CHECK(!failing.live_count);
                    break;
                }
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !failing.live_count &&
                      !failing.metadata_error);
            }
        }
    }
}

static uint64_t state = UINT64_C(88172645463325252);

static uint64_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

/* `bytes` of `size` read from an exact heap copy, so a read past them is the sanitizer's. */
static litryn_svg_refusal exact(const unsigned char *bytes, size_t size)
{
    test_allocator_state memory = {0};
    const litryn_allocator a = test_allocator_make(&memory);
    unsigned char *copy = NULL;
    CHECK(litryn_allocate(a, size ? size : 1, 1, (void **)&copy) == LITRYN_OK);
    memcpy(copy, bytes, size);
    const litryn_svg_refusal why = outcome(copy, size, (size_t)4 << 20);
    litryn_deallocate(a, copy, size ? size : 1, 1);
    return why;
}

static void corruptions(void)
{
    size_t admitted = 0;
    size_t refused = 0;
    static const unsigned char marks[] = "<>&;\"'/=#()%-.e, \nMLCAZ0123456789";
    for (size_t i = 0; i < sizeof(svg_fixtures) / sizeof(svg_fixtures[0]); ++i)
    {
        const svg_fixture *f = &svg_fixtures[i];
        for (unsigned round = 0; round < 1200; ++round)
        {
            static unsigned char e[8192];
            CHECK(f->size <= sizeof(e));
            memcpy(e, f->bytes, f->size);
            const uint64_t v = next();
            size_t size = f->size;
            if (v % 4 == 0)
            {
                size = (size_t)(v >> 8) % f->size;
            }
            else
            {
                for (unsigned k = 0; k < 1 + (unsigned)((v >> 4) % 6); ++k)
                {
                    const uint64_t w = next();
                    const size_t at = (size_t)(w >> 16) % f->size;
                    e[at] = v % 4 == 1   ? (unsigned char)(w >> 8)
                            : v % 4 == 2 ? (unsigned char)(e[at] ^ (1u << (w % 8)))
                                         : marks[(w >> 8) % (sizeof(marks) - 1)];
                }
            }
            const litryn_svg_refusal why = exact(e, size);
            admitted += why == LITRYN_SVG_ADMITTED;
            refused += why != LITRYN_SVG_ADMITTED;
        }
    }
    CHECK(admitted && refused);
    /* Path data, transform lists and style declarations, each fuzzed alone. */
    static const char *const before[3] = {
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\"><path stroke=\"red\" "
        "d=\"",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\"><g transform=\"",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\"><rect width=\"1\" "
        "height=\"1\" style=\""};
    static const char *const after[3] = {
        "\"/></svg>", "\"><rect width=\"1\" height=\"1\"/></g></svg>", "\"/></svg>"};
    static const char *const words[3] = {
        "MmLlHhVvCcSsQqTtAaZz0123456789.-+e, ",
        "matrix translate scale rotate skewX skewY ( ) , - . 0 1 2 3 9 e ",
        "fill stroke opacity stroke-width : ; red #123 url(#a) none 0.5 1 2 inherit - ",
    };
    size_t per[3] = {0, 0, 0};
    for (unsigned round = 0; round < 6000; ++round)
    {
        const unsigned kind = round % 3;
        char value[160];
        size_t n = 0;
        const size_t length = (size_t)(next() % 120);
        const char *w = words[kind];
        const size_t wl = strlen(w);
        while (n < length)
        {
            if (kind == 0)
            {
                /* A command and about its count of numbers, now and then a stray character. */
                static const char commands[] = "MmLlHhVvCcSsQqTtAaZz";
                static const unsigned counts[] = {2, 2, 2, 2, 1, 1, 1, 1, 6, 6,
                                                  4, 4, 4, 4, 2, 2, 7, 7, 0, 0};
                const size_t c = n ? (size_t)(next() % 20) : 0;
                const unsigned args = counts[c] + (next() % 8 == 0 ? 1u : 0u);
                char piece[96];
                int m = snprintf(piece, sizeof(piece), "%c", commands[c]);
                for (unsigned a = 0; a < args && m < 80; ++a)
                {
                    const uint64_t r = next();
                    m += snprintf(piece + m, sizeof(piece) - (size_t)m,
                                  (c == 16 || c == 17) && (a == 3 || a == 4) ? "%u"
                                  : r % 3 == 0                               ? "-%u.%u "
                                                                             : "%u,%u ",
                                  (unsigned)(r % 50), (unsigned)(r >> 8) % 10);
                }
                if (next() % 10 == 0)
                {
                    piece[next() % (size_t)m] = w[next() % wl];
                }
                for (int k = 0; k < m && n < length; ++k)
                {
                    value[n++] = piece[k];
                }
            }
            else
            {
                /* Whole words of the vocabulary, then a character now and then. */
                size_t start = (size_t)(next() % wl);
                while (start && w[start - 1] != ' ')
                {
                    --start;
                }
                while (start < wl && w[start] != ' ' && n < length)
                {
                    value[n++] = w[start++];
                }
                if (n < length)
                {
                    value[n++] = next() % 5 ? ' ' : w[next() % wl];
                }
            }
        }
        value[n] = 0;
        for (size_t k = 0; k < n; ++k)
        {
            value[k] = value[k] == '"' || value[k] == '<' || value[k] == '&' ? ' ' : value[k];
        }
        char svg[512];
        snprintf(svg, sizeof(svg), "%s%s%s", before[kind], value, after[kind]);
        per[kind] += exact((const unsigned char *)svg, strlen(svg)) == LITRYN_SVG_ADMITTED;
    }
    CHECK(per[0] && per[1] && per[2]);
    printf("corruptions: %zu read, %zu refused; parsers read %zu, %zu, %zu\n", admitted, refused,
           per[0], per[1], per[2]);
}

int main(void)
{
    fixtures();
    sizes();
    parsers();
    xml();
    refusals();
    bounds();
    corruptions();
    puts("PASS svg: shapes, every path command and arcs, transforms, gradients, clips, the "
         "viewport, sizes, styles and exporters' files read; scripts, references, embeds, "
         "effects, style sheets, animation, text, what is not drawn, malformed XML and the "
         "bounds refused; memory, allocation failure and random corruption refused or read in "
         "bounds");
    return 0;
}
