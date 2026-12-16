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
                          (it->gradient.count >= 2 && it->gradient.first <= d.stop_count &&
                           it->gradient.count <= d.stop_count - it->gradient.first));
                }
                if (it->kind == LITRYN_SVG_TEXT_RUN)
                {
                    CHECK(it->text_length && it->text_first + it->text_length <= d.text_bytes);
                    CHECK(it->family_first + it->family_length <= d.text_bytes);
                    CHECK(it->weight >= 1 && it->weight <= 1000 && it->anchor < 3 && it->size > 0);
                }
                if (it->kind == LITRYN_SVG_OPEN && it->clip_count)
                {
                    CHECK(it->clip_first + it->clip_count <= d.segment_count);
                }
                CHECK(it->dash_count % 2 == 0 && it->dash_first <= d.dash_count &&
                      it->dash_count <= d.dash_count - it->dash_first);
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
    const litryn_result r = litryn_svg_read(litryn_allocator_system(), (const unsigned char *)svg,
                                            strlen(svg), MEMORY, LITRYN_SVG_ITEMS, true, &d, &why);
    CHECK(r == LITRYN_OK);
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
                                  (int64_t)it->gradient.count,
                                  it->gradient.radial,
                                  it->gradient.geometry[0],
                                  it->gradient.geometry[1],
                                  it->gradient.geometry[2],
                                  it->gradient.geometry[3],
                                  it->width,
                                  it->miter,
                                  it->cap,
                                  it->join,
                                  (int64_t)it->dash_count};
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
        {
            h = fold(h, fields[i]);
        }
        /* An elliptic radial gradient's second radius (none folded for a circle, so earlier
         * digests stand). */
        const int64_t *gg = it->gradient.geometry;
        if (it->gradient.radial && (gg[4] || gg[5] != gg[2]))
        {
            h = fold(fold(h, gg[4]), gg[5]);
        }
        /* A decoration's style and thickness, where not solid and the face's. */
        if (it->decoration_style || it->thick)
        {
            h = fold(fold(fold(h, it->decoration_style), it->thick), it->thickness);
        }
        /* Its skip-ink, where not auto. */
        if (it->skip_ink)
        {
            h = fold(h, it->skip_ink);
        }
        if (it->kind == LITRYN_SVG_TEXT_RUN)
        {
            const int64_t run[] = {it->x, it->y, it->size, it->weight, it->italic, it->anchor};
            for (size_t i = 0; i < sizeof(run) / sizeof(run[0]); ++i)
            {
                h = fold(h, run[i]);
            }
            for (size_t i = 0; i < it->text_length; ++i)
            {
                h = fold(h, (unsigned char)d->text[it->text_first + i]);
            }
            for (size_t i = 0; i < it->family_length; ++i)
            {
                h = fold(h, (unsigned char)d->text[it->family_first + i]);
            }
            /* A positioned run's places, its start and whether it paints (none folded for a run
             * at its own x and y, so earlier digests stand). */
            for (size_t i = 0; it->place_count && i < it->place_count; ++i)
            {
                const litryn_svg_place *p = &d->places[it->place_first + i];
                const int64_t place[] = {p->set, p->x, p->y, p->dx, p->dy, p->turn[0], p->turn[1]};
                for (size_t j = 0; j < sizeof(place) / sizeof(place[0]); ++j)
                {
                    h = fold(h, place[j]);
                }
            }
            if (it->place_count)
            {
                h = fold(fold(h, it->start), it->unpainted);
            }
            /* A run on a textPath: its path (none folded for one off a path). */
            if (it->path)
            {
                const litryn_svg_text_path *p = &d->paths[it->path - 1];
                const int64_t path[] = {(int64_t)it->path, (int64_t)p->first, (int64_t)p->count,
                                        p->offset,         p->percent,        p->right,
                                        p->stretch};
                for (size_t j = 0; j < sizeof(path) / sizeof(path[0]); ++j)
                {
                    h = fold(h, path[j]);
                }
            }
        }
        for (size_t i = 0; i < it->dash_count; ++i)
        {
            h = fold(h, d->dashes[it->dash_first + i]);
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
                    {"figma.svg", {2, 3}, {1, 2}, 5, UINT64_C(0xbae6792bbd48ee68)},
                    {"text.svg", {300, 127}, {100, 127}, 8, UINT64_C(0x17bee35af4a32b65)},
                    {"positioned.svg", {300, 127}, {100, 127}, 4, UINT64_C(0xa9d7f58d1a1416e2)},
                    {"text-path.svg", {300, 127}, {100, 127}, 6, UINT64_C(0xc6d3645c4e868b29)}};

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
          d.dashes[d.items[1].dash_first + 3] == Q(1) && d.items[1].miter == Q(8) &&
          d.items[1].cap == 2 && d.items[1].join == 1);
    CHECK(d.items[3].dash_count == 0);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Any number of dashes and stops: a list of 21 lengths, doubled, held once for the two
     * strokes naming it, and a gradient of 40 stops held once for the two shapes it fills. */
    char many[4096];
    int at = snprintf(many, sizeof many,
                      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\">"
                      "<linearGradient id=\"g\">");
    for (int k = 0; k < 40; ++k)
    {
        at += snprintf(many + at, sizeof many - (size_t)at,
                       "<stop offset=\"%d%%\" stop-color=\"#%02x0000\"/>", k * 2, k);
    }
    at += snprintf(many + at, sizeof many - (size_t)at, "</linearGradient>");
    for (int shape = 0; shape < 2; ++shape)
    {
        at += snprintf(many + at, sizeof many - (size_t)at,
                       "<rect fill=\"url(#g)\" width=\"4\" height=\"4\"/><path d=\"M0 0h9\" "
                       "stroke=\"#000\" fill=\"none\" stroke-dasharray=\"1 2 3 4 5 6 7 8 9 1 2 3 "
                       "4 5 6 7 8 9 1 2 3\"/>");
    }
    snprintf(many + at, sizeof many - (size_t)at, "</svg>");
    d = read_kept(many);
    CHECK(d.item_count == 4 && d.items[0].kind == LITRYN_SVG_FILL &&
          d.items[0].gradient.count == 40 &&
          d.items[2].gradient.first == d.items[0].gradient.first && d.stop_count == 40 &&
          d.stops[d.items[0].gradient.first + 39].rgb[0] == 39 &&
          d.stops[d.items[0].gradient.first + 39].at_numerator == 78);
    CHECK(d.items[1].kind == LITRYN_SVG_STROKE && d.items[1].dash_count == 42 &&
          d.items[3].dash_first == d.items[1].dash_first && d.dash_count == 42 &&
          d.dashes[d.items[1].dash_first + 20] == Q(3) &&
          d.dashes[d.items[1].dash_first + 21] == Q(1));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* An id of any length: a gradient and a clip named past 256 bytes are found whole. */
    char named[4096];
    char id[401];
    memset(id, 'g', 400);
    id[400] = 0;
    snprintf(named, sizeof named,
             "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\">"
             "<linearGradient id=\"%s\"><stop offset=\"0\" stop-color=\"#f00\"/>"
             "<stop offset=\"1\" stop-color=\"#00f\"/></linearGradient>"
             "<clipPath id=\"c%s\"><rect width=\"2\" height=\"2\"/></clipPath>"
             "<rect fill=\"url(#%s)\" clip-path=\"url('#c%s')\" width=\"4\" height=\"4\"/>"
             "</svg>",
             id, id, id, id);
    d = read_kept(named);
    bool filled = false;
    for (size_t k = 0; k < d.item_count; ++k)
    {
        filled |= d.items[k].kind == LITRYN_SVG_FILL && d.items[k].gradient.count == 2;
    }
    CHECK(filled && d.item_count > 1);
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
        {"<textPath href=\"#p\">Hi</textPath>", LITRYN_SVG_TEXT},
        {"<text><textPath>Hi</textPath></text>", LITRYN_SVG_MALFORMED},
        {"<text textLength=\"-1\">Hi</text>", LITRYN_SVG_MALFORMED},
        {"<text><tspan x=\"1\" y=\"1\" transform=\"scale(2)\">a</tspan></text>",
         LITRYN_SVG_MALFORMED},
        {"<g style=\"letter-spacing: 1em\"><text>a</text></g>", LITRYN_SVG_UNSUPPORTED},
        {"<g style=\"letter-spacing: 1em\"><rect width=\"1\" height=\"1\"/></g>",
         LITRYN_SVG_ADMITTED},
        {"<text lengthAdjust=\"stretch\">Hi</text>", LITRYN_SVG_MALFORMED},
        {"<text><textPath href=\"#none\">Hi</textPath></text>", LITRYN_SVG_MALFORMED},
        {"<g id=\"p\"/><text><textPath href=\"#p\">Hi</textPath></text>", LITRYN_SVG_MALFORMED},
        {"<text><textPath path=\"M0 0h9\" side=\"up\">Hi</textPath></text>", LITRYN_SVG_MALFORMED},
        {"<text><textPath path=\"M0 0h9\" method=\"warp\">Hi</textPath></text>",
         LITRYN_SVG_MALFORMED},
        {"<text><textPath path=\"M0 0h9\"><textPath path=\"M0 0h9\">Hi</textPath></textPath>"
         "</text>",
         LITRYN_SVG_TEXT},
        {"<text><textPath path=\"M0 0h9\" startOffset=\"1em\">Hi</textPath></text>",
         LITRYN_SVG_UNSUPPORTED},
        {"<text><tref href=\"#t\" x=\"1\" y=\"1\"/></text>", LITRYN_SVG_MALFORMED},
        {"<g><tref href=\"#t\" x=\"1\" y=\"1\"/></g>", LITRYN_SVG_TEXT},
        {"<clipPath id=\"c\"><text>Hi</text></clipPath>"
         "<rect clip-path=\"url(#c)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_TEXT},
        {"<g><tspan/></g>", LITRYN_SVG_TEXT},
        {"<use href=\"#a\"/>", LITRYN_SVG_MALFORMED},
        {"<g id=\"a\"><use href=\"#a\"/></g>", LITRYN_SVG_MALFORMED},
        {"<use id=\"a\" href=\"#b\"/><use id=\"b\" href=\"#a\"/>", LITRYN_SVG_MALFORMED},
        {"<svg width=\"1\" height=\"1\" overflow=\"sometimes\"/>", LITRYN_SVG_MALFORMED},
        {"<svg width=\"1\" height=\"1\" style=\"fill: red; overflow: sometimes\"/>",
         LITRYN_SVG_MALFORMED},
        {"<path d=\"M0 0h1\" marker-end=\"url(#m)\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<pattern id=\"p\"/><rect fill=\"url(#p)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<a><rect width=\"1\" height=\"1\"/></a>", LITRYN_SVG_UNSUPPORTED},
        {"<switch/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect visibility=\"hidden\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect paint-order=\"stroke\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect vector-effect=\"non-scaling-stroke\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-dashoffset=\"2\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-dasharray=\"1 0\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-linejoin=\"arcs\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path d=\"M0 0h1\" stroke=\"red\" stroke-dasharray=\"10%\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect width=\"2em\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<rect frobnicate=\"1\" width=\"1\" height=\"1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<path pathLength=\"10\" d=\"M0 0h1\"/>", LITRYN_SVG_UNSUPPORTED},
        {"<linearGradient id=\"g\" spreadMethod=\"reflect\"><stop/><stop offset=\"1\"/>"
         "</linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<radialGradient id=\"g\" fx=\"0.2\"><stop/><stop offset=\"1\"/></radialGradient>"
         "<rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
         LITRYN_SVG_UNSUPPORTED},
        {"<radialGradient id=\"g\" r=\"-1\"><stop/><stop offset=\"1\"/></radialGradient>"
         "<rect fill=\"url(#g)\" width=\"2\" height=\"1\"/>",
         LITRYN_SVG_MALFORMED},
        {"<linearGradient id=\"g\"><stop/><stop offset=\"1\" stop-opacity=\"0.5\"/>"
         "</linearGradient><rect fill=\"url(#g)\" width=\"1\" height=\"1\"/>",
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

/* Each drawing equal to the same written out by hand: its records alike. */
static void same_drawing(const char *a, const char *b)
{
    litryn_svg_drawing x = read_kept(a), y = read_kept(b);
    if (records(&x) != records(&y) || x.item_count != y.item_count)
    {
        fprintf(stderr, "not the same drawing:\n%s\n%s\n", a, b);
    }
    CHECK(records(&x) == records(&y) && x.item_count == y.item_count && x.item_count);
    litryn_svg_release(litryn_allocator_system(), &x);
    litryn_svg_release(litryn_allocator_system(), &y);
}

#define SQUARE(body) \
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\" viewBox=\"0 0 200 " \
    "200\">" body "</svg>"

/* Percentages (SVG 2 §8.8): of the viewport's width for x, cx, x1, x2, width and rx, its height
 * for y, cy, y1, y2, height and ry, its diagonal for r and stroke-width; the viewBox's size where
 * there is one, else the natural size in px. */
static void percentages(void)
{
    same_drawing(DOC("<rect x=\"25%\" y=\"50%\" width=\"50%\" height=\"10%\" rx=\"4%\" "
                     "ry=\"2%\"/>"),
                 DOC("<rect x=\"25\" y=\"25\" width=\"50\" height=\"5\" rx=\"4\" ry=\"1\"/>"));
    same_drawing(
        SQUARE("<circle cx=\"50%\" cy=\"25%\" r=\"10%\" stroke=\"red\" "
               "stroke-width=\"1%\"/>"),
        SQUARE("<circle cx=\"100\" cy=\"50\" r=\"20\" stroke=\"red\" stroke-width=\"2\"/>"));
    same_drawing(SQUARE("<line x1=\"0\" y1=\"50%\" x2=\"100%\" y2=\"50%\" stroke=\"red\"/>"
                        "<ellipse cx=\"50%\" cy=\"50%\" rx=\"25%\" ry=\"5%\"/>"),
                 SQUARE("<line x1=\"0\" y1=\"100\" x2=\"200\" y2=\"100\" stroke=\"red\"/>"
                        "<ellipse cx=\"100\" cy=\"100\" rx=\"50\" ry=\"10\"/>"));
    /* A clip path's shape, in user space, alike. */
    same_drawing(SQUARE("<clipPath id=\"c\"><rect width=\"50%\" height=\"50%\"/></clipPath>"
                        "<rect clip-path=\"url(#c)\" width=\"200\" height=\"200\"/>"),
                 SQUARE("<clipPath id=\"c\"><rect width=\"100\" height=\"100\"/></clipPath>"
                        "<rect clip-path=\"url(#c)\" width=\"200\" height=\"200\"/>"));
}

/* Nested viewports and `use` (SVG 2 §8.2, §5.6), each equal to the same written out with groups,
 * a transform and a clip path; a symbol alone draws nothing. */
static void viewports_and_uses(void)
{
    same_drawing(DOC("<svg x=\"10\" y=\"5\" width=\"20\" height=\"10\" viewBox=\"0 0 2 1\">"
                     "<rect width=\"1\" height=\"1\"/></svg>"),
                 DOC("<clipPath id=\"c\"><rect x=\"10\" y=\"5\" width=\"20\" height=\"10\"/>"
                     "</clipPath><g clip-path=\"url(#c)\"><g transform=\"matrix(10 0 0 10 10 5)\">"
                     "<rect width=\"1\" height=\"1\"/></g></g>"));
    same_drawing(
        DOC("<svg x=\"10\" y=\"5\" width=\"20\" height=\"10\" viewBox=\"0 0 2 1\" "
            "overflow=\"visible\"><rect width=\"1\" height=\"1\"/></svg>"),
        DOC("<g transform=\"matrix(10 0 0 10 10 5)\"><rect width=\"1\" height=\"1\"/></g>"));
    /* `overflow` in its style, which wins over the attribute, as CSS does. */
    same_drawing(
        DOC("<svg x=\"10\" y=\"5\" width=\"20\" height=\"10\" viewBox=\"0 0 2 1\" "
            "overflow=\"hidden\" style=\"fill: red; Overflow : visible\"><rect width=\"1\" "
            "height=\"1\"/></svg>"),
        DOC("<g transform=\"matrix(10 0 0 10 10 5)\" fill=\"red\"><rect width=\"1\" "
            "height=\"1\"/></g>"));
    same_drawing(DOC("<svg x=\"10\" y=\"5\" width=\"20\" height=\"10\" viewBox=\"0 0 2 1\" "
                     "overflow=\"visible\" style=\"overflow: hidden\">"
                     "<rect width=\"1\" height=\"1\"/></svg>"),
                 DOC("<clipPath id=\"c\"><rect x=\"10\" y=\"5\" width=\"20\" height=\"10\"/>"
                     "</clipPath><g clip-path=\"url(#c)\"><g transform=\"matrix(10 0 0 10 10 5)\">"
                     "<rect width=\"1\" height=\"1\"/></g></g>"));
    /* Its percentages are of its own viewBox; its own width and height of the viewport around. */
    same_drawing(DOC("<svg width=\"20%\" height=\"20%\" viewBox=\"0 0 200 100\" "
                     "overflow=\"visible\"><rect width=\"50%\" height=\"50%\"/></svg>"),
                 DOC("<g transform=\"scale(0.1)\"><rect width=\"100\" height=\"50\"/></g>"));
    same_drawing(DOC("<defs><rect id=\"r\" width=\"2\" height=\"3\"/></defs>"
                     "<use href=\"#r\" x=\"4\" y=\"5\" fill=\"red\"/>"),
                 DOC("<g transform=\"translate(4 5)\"><rect width=\"2\" height=\"3\" "
                     "fill=\"red\"/></g>"));
    same_drawing(DOC("<symbol id=\"s\" viewBox=\"0 0 1 1\"><rect width=\"1\" height=\"1\"/>"
                     "</symbol><use href=\"#s\" x=\"2\" y=\"3\" width=\"10\" height=\"10\"/>"
                     "<g id=\"g\"><circle r=\"1\"/></g><use href=\"#g\" x=\"20\"/>"),
                 DOC("<g transform=\"translate(2 3)\"><svg width=\"10\" height=\"10\" "
                     "viewBox=\"0 0 1 1\"><rect width=\"1\" height=\"1\"/></svg></g>"
                     "<g><circle r=\"1\"/></g><g transform=\"translate(20 0)\"><g><circle "
                     "r=\"1\"/></g></g>"));
    CHECK(text(DOC("<symbol id=\"s\"><rect width=\"1\" height=\"1\"/></symbol>")) ==
          LITRYN_SVG_ADMITTED);
    /* Uses of uses double what they draw: past the file's element bound, refused. */
    char chain[4096];
    size_t n = (size_t)snprintf(chain, sizeof(chain),
                                "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" "
                                "height=\"9\"><defs><g id=\"a0\"/>");
    for (int k = 1; k < 20; ++k)
    {
        n += (size_t)snprintf(chain + n, sizeof(chain) - n,
                              "<g id=\"a%d\"><use href=\"#a%d\"/><use href=\"#a%d\"/></g>", k,
                              k - 1, k - 1);
    }
    snprintf(chain + n, sizeof(chain) - n, "</defs><use href=\"#a19\"/></svg>");
    CHECK(text(chain) == LITRYN_SVG_BOUND);
}

/* One run's characters and family, as the drawing holds them. */
static bool run_is(const litryn_svg_drawing *d, const litryn_svg_item *it, const char *chars,
                   const char *family)
{
    return it->kind == LITRYN_SVG_TEXT_RUN && it->text_length == strlen(chars) &&
           !memcmp(d->text + it->text_first, chars, it->text_length) &&
           it->family_length == strlen(family) &&
           !memcmp(d->text + it->family_first, family, it->family_length);
}

/* A positioned run's place `k`: its set bits and values (user units; rotate's sine). */
static bool place_is(const litryn_svg_drawing *d, const litryn_svg_item *it, size_t k, unsigned set,
                     double x, double y, double dx, double dy, double sine)
{
    if (k >= it->place_count)
    {
        return false;
    }
    const litryn_svg_place *p = &d->places[it->place_first + k];
    const int64_t turn = (int64_t)(sine * 4294967296.0);
    return p->set == set && (!(set & 1u) || p->x == Q(x)) && (!(set & 2u) || p->y == Q(y)) &&
           (!(set & 4u) || p->dx == Q(dx)) && (!(set & 8u) || p->dy == Q(dy)) &&
           (!(set & 16u) || (p->turn[1] > turn - 2 && p->turn[1] < turn + 2));
}

/* A positioned text (SVG 2 §11.5.1): each character's x, y, dx, dy and rotate from its element's
 * lists, else its text's, indexed in UTF-16 code units, rotate's last value repeating; runs going
 * on from the one before, one space joining them where white space collapses; a transparent run
 * laid out unpainted, one not displayed out of the text; a text whose runs each stand at their own
 * x and y has no places. */
/* A textPath's runs (SVG 2 §11.8): its path in the text's user units through the named element's
 * own transform, its start offset, side and method; its characters' y ignored, its first starting
 * a chunk on the path; a run after it off the path. */
static void text_paths(void)
{
    litryn_svg_drawing d = read_kept(DOC(
        "<defs><path id=\"p\" d=\"M0 0 L10 0\" transform=\"translate(1 2)\"/></defs><text x=\"5\" "
        "y=\"7\">a<textPath href=\"#p\" startOffset=\"25%\" side=\"right\" "
        "method=\"stretch\">b<tspan y=\"9\" dx=\"3\">c</tspan></textPath>d</text>"));
    CHECK(d.path_count == 1 && d.paths[0].count == 2 && d.paths[0].percent &&
          d.paths[0].offset == Q(0.25) && d.paths[0].right && d.paths[0].stretch);
    const litryn_path_segment *s = &d.segments[d.paths[0].first];
    CHECK(s[0].x[0] == Q(1) && s[0].y[0] == Q(2) && s[1].x[0] == Q(11) && s[1].y[0] == Q(2));
    CHECK(d.item_count == 4 && !d.items[0].path && d.items[1].path == 1 && d.items[2].path == 1 &&
          !d.items[3].path && d.items[0].start && !d.items[1].start);
    CHECK(place_is(&d, &d.items[0], 0, 1 | 2, 5, 7, 0, 0, 0) &&
          place_is(&d, &d.items[1], 0, 1 | 2, 0, 0, 0, 0, 0) &&
          place_is(&d, &d.items[2], 0, 4, 0, 0, 3, 0, 0) &&
          place_is(&d, &d.items[3], 0, 0, 0, 0, 0, 0, 0));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* An inline path and a circle's equivalent path (from (cx + r, cy), clockwise); a length. */
    d = read_kept(DOC("<defs><circle id=\"c\" cx=\"5\" cy=\"5\" r=\"2\"/></defs><text><textPath "
                      "path=\"M0 0h4\" startOffset=\"2\">a</textPath><textPath href=\"#c\" "
                      "spacing=\"auto\">b</textPath></text>"));
    CHECK(d.path_count == 2 && !d.paths[0].percent && d.paths[0].offset == Q(2) &&
          !d.paths[0].right && !d.paths[0].stretch && d.items[0].path == 1 &&
          d.items[1].path == 2 && d.segments[d.paths[1].first].x[0] == Q(7) &&
          d.segments[d.paths[1].first].y[0] == Q(5));
    litryn_svg_release(litryn_allocator_system(), &d);
}

/* textLength and lengthAdjust (SVG 2 §11.5.2): each element's fit, its runs naming theirs,
 * outermost first; a text with one is positioned. */
static void text_fits(void)
{
    litryn_svg_drawing d = read_kept(
        DOC("<text x=\"1\" y=\"2\" textLength=\"50\" lengthAdjust=\"spacingAndGlyphs\">ab<tspan "
            "textLength=\"10%\">cd</tspan><textPath path=\"M0 0h9\" textLength=\"7\">e"
            "</textPath></text><text x=\"1\" y=\"2\" textLength=\"5\">f</text>"));
    CHECK(d.fit_count == 4 && d.fits[0].length == Q(50) && d.fits[0].glyphs &&
          d.fits[1].length == Q(10) && !d.fits[1].glyphs && d.fits[2].length == Q(7) &&
          d.fits[3].length == Q(5));
    CHECK(d.item_count == 4 && d.items[0].fit[0] == 1 && !d.items[0].fit[1] && !d.items[0].fit[2] &&
          d.items[1].fit[0] == 1 && d.items[1].fit[2] == 2 && d.items[2].fit[1] == 3 &&
          d.items[3].fit[0] == 4 && d.items[3].place_count == 1);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* xml:space="preserve" (inherited): every white space character a space, kept, CR LF one;
     * a run beside it collapsed. */
    d = read_kept(
        DOC("<g xml:space=\"preserve\"><text x=\"1\" y=\"2\" font-family=\"F\">  a\r\n\tb  "
            "</text></g><text x=\"1\" y=\"2\" font-family=\"F\"> c  "
            "<tspan xml:space=\"preserve\"> d </tspan></text>"));
    CHECK(d.item_count == 3 && run_is(&d, &d.items[0], "  a  b  ", "F") &&
          run_is(&d, &d.items[1], "c ", "F") && run_is(&d, &d.items[2], " d ", "F"));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A tspan's clip: a scope about its run alone, not the text after it. */
    d = read_kept(DOC("<clipPath id=\"c\"><rect width=\"5\" height=\"5\"/></clipPath>"
                      "<text x=\"1\" y=\"2\" font-family=\"F\"><tspan clip-path=\"url(#c)\">ll"
                      "</tspan>mm<tspan>nn</tspan></text>"));
    CHECK(d.item_count == 5 && d.items[0].kind == LITRYN_SVG_OPEN && d.items[0].clip_count == 5 &&
          run_is(&d, &d.items[1], "ll", "F") && d.items[2].kind == LITRYN_SVG_CLOSE &&
          run_is(&d, &d.items[3], "mm", "F") && run_is(&d, &d.items[4], "nn", "F"));
    litryn_svg_release(litryn_allocator_system(), &d);
}

/* A gradient fill on text (SVG 2 §13.2, §8.10): one in user units placed as it is read, one in
 * its object's box units kept for the box its text's glyph cells give at paint, a text with either
 * positioned; one stop a colour, none no fill. litryn_svg_gradient_place maps a box gradient onto
 * a box as a shape's: its vector across the box, a radial one only under a similarity. */
static void text_gradients(void)
{
    litryn_svg_drawing d = read_kept(DOC(
        "<defs><linearGradient id=\"b\" x2=\"0\" y2=\"1\"><stop stop-color=\"#f00\"/><stop "
        "offset=\"1\" stop-color=\"#00f\"/></linearGradient><linearGradient id=\"u\" "
        "gradientUnits=\"userSpaceOnUse\" x1=\"1\" x2=\"9\"><stop stop-color=\"#0f0\"/><stop "
        "offset=\"1\"/></linearGradient><radialGradient id=\"one\"><stop stop-color=\"#123456\"/>"
        "</radialGradient><linearGradient id=\"none\"/></defs><text x=\"1\" y=\"2\" "
        "fill=\"url(#b)\">ab<tspan fill=\"url(#u)\">c</tspan><tspan fill=\"url(#one)\">d</tspan>"
        "<tspan fill=\"url(#none)\">e</tspan></text><text x=\"1\" y=\"2\">f<tspan "
        "fill=\"url(#u)\">g</tspan></text>"));
    CHECK(d.item_count == 6 && d.gradient_count == 1 && !d.gradients[0].user &&
          d.gradients[0].stops.count == 2 && d.gradients[0].geometry[2] == 0 &&
          d.gradients[0].geometry[3] == 1);
    const litryn_svg_item *it = d.items;
    CHECK(it[0].box_gradient == 1 && !it[0].gradient.count && it[0].place_count == 2 &&
          !it[1].box_gradient && it[1].gradient.count == 2 && it[1].gradient.geometry[0] == Q(1) &&
          it[1].gradient.geometry[2] == Q(9) && !it[2].box_gradient && !it[2].gradient.count &&
          it[2].rgb[0] == 0x12 && it[2].rgb[2] == 0x56 && !it[2].unpainted && it[3].unpainted);
    /* A gradient on a tspan alone positions its text. */
    CHECK(it[4].place_count == 1 && it[5].place_count == 1 && it[5].gradient.count == 2);
    /* Onto a box from (10, 20) to (110, 70): top to bottom; a turned vector stays at right angles
     * to its lines of equal colour, which the box's stretch leaves parallel. */
    litryn_svg_gradient g;
    unsigned char rgb[3];
    bool none = false;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    const double box[4] = {10, 20, 110, 70};
    CHECK(litryn_svg_gradient_place(&d.gradients[0], d.stops, box, &g, rgb, &none, &why) && !none &&
          g.count == 2 && g.geometry[0] == Q(10) && g.geometry[1] == Q(20) &&
          g.geometry[2] == Q(10) && g.geometry[3] == Q(70));
    litryn_svg_box_gradient turned = d.gradients[0];
    /* From (0, 0) to (1, 1) of the box: its lines of equal colour, along (-100, 50) in user
     * units, at right angles to a vector from (10, 20) to the line through (110, 70), (50, 100). */
    turned.geometry[2] = 1;
    CHECK(litryn_svg_gradient_place(&turned, d.stops, box, &g, rgb, &none, &why) && !none &&
          g.geometry[0] == Q(10) && g.geometry[1] == Q(20) && g.geometry[2] == Q(50) &&
          g.geometry[3] == Q(100));
    const double flat[4] = {10, 20, 110, 20};
    CHECK(litryn_svg_gradient_place(&d.gradients[0], d.stops, flat, &g, rgb, &none, &why) && none);
    /* A radial one on the box 100 by 50 is the ellipse of radii 50 and 25 about its centre; on
     * a square one a circle, its radii (r, 0) and (0, r). */
    turned.stops.radial = true;
    turned.geometry[0] = turned.geometry[1] = turned.geometry[2] = 0.5;
    CHECK(litryn_svg_gradient_place(&turned, d.stops, box, &g, rgb, &none, &why) && !none &&
          g.radial && g.geometry[0] == Q(60) && g.geometry[1] == Q(45) && g.geometry[2] == Q(50) &&
          g.geometry[3] == 0 && g.geometry[4] == 0 && g.geometry[5] == Q(25));
    const double square[4] = {0, 0, 4, 4};
    CHECK(litryn_svg_gradient_place(&turned, d.stops, square, &g, rgb, &none, &why) && g.radial &&
          g.geometry[0] == Q(2) && g.geometry[1] == Q(2) && g.geometry[2] == Q(2) &&
          g.geometry[3] == 0 && g.geometry[4] == 0 && g.geometry[5] == Q(2));
    litryn_svg_release(litryn_allocator_system(), &d);
}

/* Radial gradients under any map (SVG 1.1 §13.2.3): a circle under a similarity, turned or not,
 * is written (r, 0, 0, r); under a skew or an unequal scale the unit circle's image, an ellipse;
 * a map with no area paints nothing, a radius of zero the last stop's colour. */
static void elliptic_gradients(void)
{
    litryn_svg_drawing d = read_kept(DOC(
        "<defs><radialGradient id=\"box\"><stop/><stop offset=\"1\" stop-color=\"#fff\"/>"
        "</radialGradient><radialGradient id=\"turned\" gradientUnits=\"userSpaceOnUse\" "
        "cx=\"10\" cy=\"20\" r=\"4\" gradientTransform=\"rotate(90)\"><stop/><stop offset=\"1\" "
        "stop-color=\"#fff\"/></radialGradient><radialGradient id=\"skew\" "
        "gradientUnits=\"userSpaceOnUse\" cx=\"0\" cy=\"0\" r=\"2\" gradientTransform=\"matrix(1 0 "
        "1 1 3 4)\">"
        "<stop/><stop offset=\"1\" stop-color=\"#fff\"/></radialGradient><radialGradient "
        "id=\"flat\" gradientTransform=\"scale(1 0)\"><stop/><stop offset=\"1\"/>"
        "</radialGradient><radialGradient id=\"zero\" r=\"0\"><stop/><stop offset=\"1\" "
        "stop-color=\"#0a0b0c\"/></radialGradient></defs>"
        "<rect x=\"10\" y=\"20\" width=\"100\" height=\"50\" fill=\"url(#box)\"/>"
        "<rect width=\"8\" height=\"8\" fill=\"url(#turned)\"/>"
        "<rect width=\"8\" height=\"8\" fill=\"url(#skew)\"/>"
        "<rect width=\"8\" height=\"8\" fill=\"url(#flat)\"/>"
        "<rect width=\"8\" height=\"8\" fill=\"url(#zero)\"/>"));
    CHECK(d.item_count == 4);
    const litryn_svg_item *it = d.items;
    const int64_t box[6] = {Q(60), Q(45), Q(50), 0, 0, Q(25)};
    const int64_t turned[6] = {Q(-20), Q(10), Q(4), 0, 0, Q(4)};
    const int64_t skew[6] = {Q(3), Q(4), Q(2), 0, Q(2), Q(2)};
    CHECK(it[0].gradient.radial && !memcmp(it[0].gradient.geometry, box, sizeof(box)) &&
          !memcmp(it[1].gradient.geometry, turned, sizeof(turned)) &&
          !memcmp(it[2].gradient.geometry, skew, sizeof(skew)));
    /* The flat one paints nothing; the one of radius zero is its last stop's colour. */
    CHECK(it[3].kind == LITRYN_SVG_FILL && !it[3].gradient.count && it[3].rgb[0] == 0x0a &&
          it[3].rgb[1] == 0x0b && it[3].rgb[2] == 0x0c);
    litryn_svg_release(litryn_allocator_system(), &d);
}

/* text-decoration (CSS Text Decoration 3, SVG 2 §11.12): a text content element's underline and
 * overline an item before its runs, its line-through one after them, each across those runs in
 * the element's own paint; a tspan's own lines across its run alone; a decorated text
 * positioned. On a container it is refused under text (3115); a colour or style other than
 * solid is 3116, a line twice or beside none malformed, blink nothing. */
static void text_decorations(void)
{
    litryn_svg_drawing d =
        read_kept(DOC("<text x=\"1\" y=\"2\" fill=\"#102030\" stroke=\"#405060\" "
                      "text-decoration=\"line-through underline\">ab<tspan fill=\"#0f0\" "
                      "text-decoration=\"overline\">c</tspan>d</text><text x=\"1\" y=\"2\" "
                      "text-decoration=\"blink\">e</text>"));
    const litryn_svg_item *it = d.items;
    CHECK(d.item_count == 7 && it[0].kind == LITRYN_SVG_TEXT_DECORATION &&
          it[0].decoration == LITRYN_SVG_UNDERLINE && it[0].decorated[0] == 1 &&
          it[0].decorated[1] == 5 && it[0].rgb[0] == 0x10 && it[0].stroked &&
          it[0].stroke_rgb[0] == 0x40 && run_is(&d, &it[1], "ab", "") &&
          it[2].kind == LITRYN_SVG_TEXT_DECORATION && it[2].decoration == LITRYN_SVG_OVERLINE &&
          it[2].decorated[0] == 3 && it[2].decorated[1] == 4 && it[2].rgb[1] == 0xff &&
          run_is(&d, &it[3], "c", "") && run_is(&d, &it[4], "d", "") &&
          it[5].kind == LITRYN_SVG_TEXT_DECORATION && it[5].decoration == LITRYN_SVG_LINE_THROUGH &&
          it[5].decorated[0] == 1 && it[5].decorated[1] == 5 && it[1].place_count == 2 &&
          run_is(&d, &it[6], "e", "") && !it[6].place_count);
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Styles, colours and thicknesses (CSS Text Decoration 3 and 4): the shorthand sets every
     * longhand, those it does not name to their initial values; the longhands in `style` alone;
     * a colour read and checked, its lines painted in the element's fill and stroke. */
    d = read_kept(
        DOC("<text x=\"1\" y=\"2\" font-size=\"20\" style=\"text-decoration: wavy rgb(1, 2, 3) "
            "underline 10%\">a</text><text x=\"1\" y=\"2\" text-decoration=\"overline dotted\" "
            "style=\"text-decoration-style: dashed; text-decoration-thickness: 2px; "
            "text-decoration-color: red\">b</text><text x=\"1\" y=\"2\" style=\"text-decoration: "
            "line-through double 3px; text-decoration: line-through\">c</text><text x=\"1\" "
            "y=\"2\" style=\"text-decoration-line: underline overline; text-decoration-thickness: "
            "from-font\">d</text>"));
    it = d.items;
    CHECK(d.item_count == 8 && it[0].decoration == LITRYN_SVG_UNDERLINE &&
          it[0].decoration_style == LITRYN_SVG_WAVY && it[0].thick && it[0].thickness == Q(2) &&
          it[2].decoration == LITRYN_SVG_OVERLINE && it[2].decoration_style == LITRYN_SVG_DASHED &&
          it[2].thick && it[2].thickness == Q(2) && it[5].decoration == LITRYN_SVG_LINE_THROUGH &&
          it[5].decoration_style == LITRYN_SVG_SOLID && !it[5].thick &&
          it[6].decoration == (LITRYN_SVG_UNDERLINE | LITRYN_SVG_OVERLINE) && !it[6].thick &&
          it[6].decoration_style == LITRYN_SVG_SOLID);
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<text text-decoration=\"underline red\">a</text>")) == LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<text text-decoration=\"underline wavy\">a</text>")) == LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<text text-decoration=\"underline solid\">a</text>")) == LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<text text-decoration=\"underline wavy dotted\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text text-decoration=\"underline red blue\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text text-decoration=\"underline -1px\">a</text>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text text-decoration=\"underline squiggly\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text style=\"text-decoration-style: underline\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text style=\"text-decoration: underline 1em\">a</text>")) ==
          LITRYN_SVG_UNSUPPORTED);
    /* text-decoration-skip-ink (CSS Text Decoration 4 §2.6): auto, none and all, inherited and
     * kept by the decorating element; another word malformed under text alone. */
    {
        static const char *const values[] = {"auto", "none", "all"};
        for (size_t k = 0; k < 3; ++k)
        {
            char doc[256];
            snprintf(doc, sizeof(doc),
                     DOC("<g style=\"text-decoration-skip-ink: %s\"><text x=\"1\" y=\"2\" "
                         "text-decoration=\"underline\">a<tspan style=\"text-decoration-skip-ink: "
                         "auto\">b</tspan></text></g>"),
                     values[k]);
            litryn_svg_drawing kept = read_kept(doc);
            CHECK(kept.item_count >= 1 && kept.items[0].kind == LITRYN_SVG_TEXT_DECORATION &&
                  kept.items[0].skip_ink == k);
            litryn_svg_release(litryn_allocator_system(), &kept);
        }
    }
    CHECK(text(DOC("<text style=\"text-decoration-skip-ink: sometimes\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<rect style=\"text-decoration-skip-ink: sometimes\" width=\"1\" "
                   "height=\"1\"/>")) == LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<text style=\"text-decoration-skip: objects\">a</text>")) ==
          LITRYN_SVG_UNSUPPORTED);
    /* The longhands are no presentation attributes (SVG 2 names the shorthand alone). */
    CHECK(text(DOC("<text text-decoration-style=\"wavy\">a</text>")) == LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<text text-decoration-skip-ink=\"none\">a</text>")) == LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<text text-decoration=\"underline underline\">a</text>")) ==
          LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text text-decoration=\"none underline\">a</text>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text text-decoration=\"none\">a</text>")) == LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<rect text-decoration=\"underline wavy\" width=\"1\" height=\"1\"/><g "
                   "text-decoration=\"underline underline\"/>")) == LITRYN_SVG_ADMITTED);
    /* A container's decoration reaches the text under it (CSS Text Decoration 3 §2.1): drawn
     * across each text whole, in the container's paint, font and line style, its underline and
     * overline before the text's own (the outermost first), its line-through after the text's
     * (the innermost first); a text's `none` does not remove it; a malformed one is refused only
     * under text. */
    d = read_kept(DOC("<g fill=\"#010203\" font-size=\"30\" style=\"text-decoration: underline "
                      "line-through dotted\"><g fill=\"#040506\" text-decoration=\"overline "
                      "line-through\"><text x=\"1\" y=\"2\" fill=\"#070809\" font-size=\"10\" "
                      "text-decoration=\"underline line-through\">a<tspan>b</tspan></text><text "
                      "x=\"1\" y=\"2\" text-decoration=\"none\">c</text></g></g>"));
    it = d.items;
    CHECK(d.item_count == 13);

    static const struct
    {
        unsigned char lines, rgb, style;
        size_t from, to;
    } nested[] = {{LITRYN_SVG_UNDERLINE, 1, LITRYN_SVG_DOTTED, 3, 7},
                  {LITRYN_SVG_OVERLINE, 4, LITRYN_SVG_SOLID, 3, 6},
                  {LITRYN_SVG_UNDERLINE, 7, LITRYN_SVG_SOLID, 3, 5},
                  {0, 0, 0, 0, 0},
                  {0, 0, 0, 0, 0},
                  {LITRYN_SVG_LINE_THROUGH, 7, LITRYN_SVG_SOLID, 3, 5},
                  {LITRYN_SVG_LINE_THROUGH, 4, LITRYN_SVG_SOLID, 3, 6},
                  {LITRYN_SVG_LINE_THROUGH, 1, LITRYN_SVG_DOTTED, 3, 7},
                  {LITRYN_SVG_UNDERLINE, 1, LITRYN_SVG_DOTTED, 10, 12},
                  {LITRYN_SVG_OVERLINE, 4, LITRYN_SVG_SOLID, 10, 11},
                  {0, 0, 0, 0, 0},
                  {LITRYN_SVG_LINE_THROUGH, 4, LITRYN_SVG_SOLID, 10, 11},
                  {LITRYN_SVG_LINE_THROUGH, 1, LITRYN_SVG_DOTTED, 10, 12}};

    for (size_t k = 0; d.item_count == 13 && k < 13; ++k)
    {
        const bool run = !nested[k].lines;
        const bool placed =
            run ? it[k].kind == LITRYN_SVG_TEXT_RUN
                : it[k].kind == LITRYN_SVG_TEXT_DECORATION && it[k].decoration == nested[k].lines &&
                      it[k].rgb[2] == nested[k].rgb + 2 &&
                      it[k].decoration_style == nested[k].style &&
                      it[k].decorated[0] == nested[k].from && it[k].decorated[1] == nested[k].to &&
                      it[k].size == Q(nested[k].rgb == 7 ? 10 : 30);
        if (!placed)
        {
            fprintf(
                stderr,
                "nested decoration item %zu: kind %d lines %d rgb %d style %d from %zu to %zu\n", k,
                (int)it[k].kind, it[k].decoration, it[k].rgb[2], it[k].decoration_style,
                it[k].decorated[0], it[k].decorated[1]);
        }
        CHECK(placed);
    }
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<g text-decoration=\"underline red\"><text>a</text></g>")) ==
          LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<g text-decoration=\"underline underline\"><text>a</text></g>")) ==
          LITRYN_SVG_MALFORMED);
    /* A decorating container's own size must be one a run could take; a use and the root decorate
     * too. */
    CHECK(text(DOC("<g font-size=\"120%\" text-decoration=\"underline\"><text font-size=\"9\">a"
                   "</text></g>")) == LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<g font-size=\"120%\"><text font-size=\"9\">a</text></g>")) ==
          LITRYN_SVG_ADMITTED);
    d = read_kept(DOC("<defs><text id=\"t\" x=\"1\" y=\"2\">a</text></defs><use href=\"#t\" "
                      "fill=\"#0a0b0c\" text-decoration=\"overline\"/>"));
    CHECK(d.item_count == 2 && d.items[0].kind == LITRYN_SVG_TEXT_DECORATION &&
          d.items[0].decoration == LITRYN_SVG_OVERLINE && d.items[0].rgb[2] == 0x0c &&
          d.items[1].kind == LITRYN_SVG_TEXT_RUN);
    litryn_svg_release(litryn_allocator_system(), &d);
    static const char root[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\" "
        "text-decoration=\"line-through\"><text x=\"1\" y=\"2\">a</text></svg>";
    d = read_kept(root);
    CHECK(d.item_count == 2 && d.items[0].kind == LITRYN_SVG_TEXT_RUN &&
          d.items[1].kind == LITRYN_SVG_TEXT_DECORATION &&
          d.items[1].decoration == LITRYN_SVG_LINE_THROUGH);
    litryn_svg_release(litryn_allocator_system(), &d);
    CHECK(text(DOC("<rect text-decoration=\"underline\" width=\"1\" height=\"1\"/>")) ==
          LITRYN_SVG_ADMITTED);
    CHECK(
        text(DOC("<text><tspan opacity=\"0.5\" text-decoration=\"underline\">a</tspan></text>")) ==
        LITRYN_SVG_UNSUPPORTED);
}

static void text_places(void)
{
    litryn_svg_drawing d = read_kept(DOC("<text x=\"1 2 3\" y=\"5\" rotate=\"90\" dy=\"0, 1\">abc"
                                         "</text>"));
    CHECK(d.item_count == 1 && d.items[0].place_count == 3 && d.items[0].start &&
          !d.items[0].unpainted && d.place_count == 3);
    CHECK(place_is(&d, &d.items[0], 0, 1 | 2 | 8 | 16, 1, 5, 0, 0, 1) &&
          place_is(&d, &d.items[0], 1, 1 | 8 | 16, 2, 0, 0, 1, 1) &&
          place_is(&d, &d.items[0], 2, 1 | 16, 3, 0, 0, 0, 1));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* An astral character takes two of a list's values, only its first its own. */
    d = read_kept(DOC("<text x=\"1 2 3\" y=\"4\">\xf0\x9d\x92\x9c"
                      "b</text>"));
    CHECK(d.items[0].place_count == 2 && place_is(&d, &d.items[0], 0, 3, 1, 4, 0, 0, 0) &&
          place_is(&d, &d.items[0], 1, 1, 3, 0, 0, 0, 0));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A text's own characters beside a tspan; a tspan with dx of its own, going on; one space
     * between runs, the file's white space collapsed, and none at the text's end. */
    d = read_kept(
        DOC("<text x=\"1\" y=\"2\" font-family=\"F\" dx=\"0 0 0 0 0 0 0 9\">ab <tspan fill=\"red\" "
            "dx=\"5 6\">cd </tspan><tspan display=\"none\">gone</tspan>"
            "<tspan opacity=\"0\">ef</tspan> g </text>"));
    CHECK(d.item_count == 4 && d.place_count == 3 + 3 + 2 + 2);
    CHECK(run_is(&d, &d.items[0], "ab ", "F") && d.items[0].start && d.items[0].place_count == 3 &&
          place_is(&d, &d.items[0], 0, 1 | 2 | 4, 1, 2, 0, 0, 0) &&
          place_is(&d, &d.items[0], 1, 4, 0, 0, 0, 0, 0) &&
          place_is(&d, &d.items[0], 2, 4, 0, 0, 0, 0, 0));
    CHECK(run_is(&d, &d.items[1], "cd ", "F") && !d.items[1].start && d.items[1].rgb[0] == 255 &&
          place_is(&d, &d.items[1], 0, 4, 0, 0, 5, 0, 0) &&
          place_is(&d, &d.items[1], 1, 4, 0, 0, 6, 0, 0) &&
          place_is(&d, &d.items[1], 2, 4, 0, 0, 0, 0, 0));
    CHECK(run_is(&d, &d.items[2], "ef", "F") && d.items[2].unpainted &&
          place_is(&d, &d.items[2], 0, 4, 0, 0, 0, 0, 0) &&
          place_is(&d, &d.items[2], 1, 4, 0, 0, 9, 0, 0));
    CHECK(run_is(&d, &d.items[3], " g", "F") && !d.items[3].start &&
          place_is(&d, &d.items[3], 0, 0, 0, 0, 0, 0, 0));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A space starting a run is its own, taking its first value; a text's last space is dropped,
     * with its run when it held only that. */
    d = read_kept(DOC("<text x=\"1\" y=\"2\" font-family=\"F\">ab<tspan dx=\"5 6\"> cd</tspan>"
                      "<tspan fill-opacity=\"0.5\"> </tspan></text>"));
    CHECK(d.item_count == 2 && d.place_count == 2 + 3 && run_is(&d, &d.items[1], " cd", "F") &&
          place_is(&d, &d.items[1], 0, 4, 0, 0, 5, 0, 0) &&
          place_is(&d, &d.items[1], 1, 4, 0, 0, 6, 0, 0));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A tspan with no y of its own positions the text; each with both does not. */
    d = read_kept(DOC("<text><tspan x=\"1\">a</tspan></text>"));
    CHECK(d.item_count == 1 && place_is(&d, &d.items[0], 0, 1, 1, 0, 0, 0, 0));
    litryn_svg_release(litryn_allocator_system(), &d);
    d = read_kept(DOC("<text><tspan x=\"1\" y=\"1\">a</tspan> <tspan x=\"2\" y=\"2\">b</tspan>"
                      "</text>"));
    CHECK(d.item_count == 2 && !d.items[0].place_count && !d.items[1].place_count &&
          !d.place_count && d.items[1].x == Q(2));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A list's malformed value, and a rotate in a unit, refuse. */
    CHECK(text(DOC("<text x=\"1 two\">ab</text>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text rotate=\"9deg\">ab</text>")) == LITRYN_SVG_MALFORMED);
}

/* Text read into runs its document sets: characters with white space collapsed, references and
 * CDATA, the family, size, weight, style and anchor inherited, a tspan's own place; every form
 * that needs glyph advances or a path refused as text, at its byte. */
static void text_runs(void)
{
    litryn_svg_drawing d = read_kept(
        DOC("<g font-family=\"Litryn Serif, serif\" font-size=\"12pt\" font-weight=\"bold\">"
            "<text x=\"10\" y=\"20\" fill=\"#ff0000\" text-anchor=\"middle\">\n  North &amp; "
            "<!-- a note -->\tsouth&#x2014;<![CDATA[<east>]]>  </text></g>"
            "<text font-style=\"italic\" style=\"font-family: Mono; font-weight: 300\">"
            "<tspan x=\"1\" y=\"2\">one</tspan> <tspan x=\"3\" y=\"4\" fill-opacity=\"0.5\" "
            "fill=\"currentColor\" color=\"blue\">two</tspan></text>"
            "<text>   </text><text fill=\"none\">gone</text>"));
    CHECK(d.text_runs == 4 && d.item_count == 5);
    const litryn_svg_item *north = &d.items[0];
    CHECK(run_is(&d, north, "North & south\xe2\x80\x94<east>", "Litryn Serif, serif"));
    CHECK(north->x == Q(10) && north->y == Q(20) && north->size == Q(16) && north->weight == 700 &&
          !north->italic && north->anchor == 1 && north->rgb[0] == 255 && !north->rgb[1]);
    CHECK(run_is(&d, &d.items[1], "one", "Mono") && d.items[1].x == Q(1) && d.items[1].y == Q(2) &&
          d.items[1].italic && d.items[1].weight == 300 && d.items[1].size == Q(16) &&
          d.items[1].anchor == 0);
    CHECK(d.items[2].kind == LITRYN_SVG_OPEN && d.items[2].opacity == Q(0.5));
    CHECK(run_is(&d, &d.items[3], "two", "Mono") && d.items[3].x == Q(3) &&
          d.items[3].rgb[2] == 255 && d.items[4].kind == LITRYN_SVG_CLOSE);
    CHECK(d.text_at == strlen("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" "
                              "height=\"50\">") +
                           strlen("<g font-family=\"Litryn Serif, serif\" font-size=\"12pt\" "
                                  "font-weight=\"bold\">"));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* A tref (SVG 1.1 §10.6) sets all of the characters of the element it names, its descendants'
     * among them, white space collapsed, in its own style and at its own place; the named text in
     * defs is not drawn there. */
    d = read_kept(DOC("<defs><text id=\"t\" font-family=\"Other\">Low <tspan x=\"0\" y=\"0\">"
                      "water</tspan>\n at  noon</text></defs><text font-family=\"Mono\">"
                      "<tref href=\"#t\" x=\"5\" y=\"6\" fill=\"#0000ff\"/> <tspan x=\"7\" "
                      "y=\"8\">tide</tspan></text>"));
    CHECK(d.text_runs == 2 && d.item_count == 2);
    CHECK(run_is(&d, &d.items[0], "Low water at noon", "Mono") && d.items[0].x == Q(5) &&
          d.items[0].y == Q(6) && d.items[0].rgb[2] == 255);
    CHECK(run_is(&d, &d.items[1], "tide", "Mono") && d.items[1].x == Q(7));
    litryn_svg_release(litryn_allocator_system(), &d);
    /* Without keeping, the runs are counted. */
    const char *const kept = DOC("<text>a</text>");
    litryn_svg_refusal why;
    CHECK(litryn_svg_read(litryn_allocator_system(), (const unsigned char *)kept, strlen(kept),
                          MEMORY, LITRYN_SVG_ITEMS, false, &d, &why) == LITRYN_OK &&
          d.text_runs == 1 && !d.items && !d.text);
    /* Initial values of what a run is not set with are read; others are refused. */
    CHECK(text(DOC("<text letter-spacing=\"normal\" word-spacing=\"0\" direction=\"ltr\" "
                   "writing-mode=\"lr-tb\" text-decoration=\"none\" kerning=\"auto\" "
                   "dominant-baseline=\"alphabetic\" font-variant=\"normal\">a</text>")) ==
          LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<g letter-spacing=\"2\"><text letter-spacing=\"normal\">a</text></g>")) ==
          LITRYN_SVG_ADMITTED);
    CHECK(text(DOC("<g letter-spacing=\"2\"><rect width=\"1\" height=\"1\"/></g>")) ==
          LITRYN_SVG_ADMITTED);
    /* Values a run cannot be set with refuse only text drawn under them: a file of shapes, its
     * text converted to outlines, reads as it did; a usable value given later clears them. */
    static const char *const unusable[] = {
        "font-size=\"large\"",          "font-size=\"1.2em\"",
        "font-size=\"120%\"",           "font-size=\"-1\"",
        "font-weight=\"bolder\"",       "font-weight=\"heavy\"",
        "font-style=\"oblique 10deg\"", "text-anchor=\"center\"",
        "xml:space=\"keep\"",           "style=\"font-size: 2ex; text-anchor: left\""};
    for (size_t k = 0; k < sizeof(unusable) / sizeof(unusable[0]); ++k)
    {
        char doc[512];
        snprintf(doc, sizeof(doc), DOC("<g %s><rect width=\"1\" height=\"1\"/></g>"), unusable[k]);
        CHECK(text(doc) == LITRYN_SVG_ADMITTED);
        snprintf(doc, sizeof(doc), DOC("<g %s><text>a</text></g>"), unusable[k]);
        CHECK(text(doc) != LITRYN_SVG_ADMITTED);
    }
    CHECK(text(DOC("<g font-size=\"large\" text-anchor=\"center\"><text font-size=\"9\" "
                   "text-anchor=\"end\">a</text></g>")) == LITRYN_SVG_ADMITTED);

    static const struct
    {
        const char *body, *at;
    } refused[] = {
        {"<text><tspan x=\"1\" y=\"1\"><tspan x=\"1\" y=\"1\">b</tspan></tspan></text>",
         "<tspan x=\"1\" y=\"1\">b"},
        {"<text font-size=\"large\">a</text>", "font-size"},
        {"<text font-weight=\"bolder\">a</text>", "font-weight"},
        {"<text font=\"12px serif\">a</text>", "font="},
        {"<text direction=\"rtl\">a</text>", "direction"},
        {"<text baseline-shift=\"super\">a</text>", "baseline-shift"},
        {"<g><tspan x=\"1\" y=\"1\">a</tspan></g>", "<tspan"},
    };

    for (size_t k = 0; k < sizeof(refused) / sizeof(refused[0]); ++k)
    {
        char doc[512];
        snprintf(doc, sizeof(doc), DOC("%s"), refused[k].body);
        CHECK(text(doc) == LITRYN_SVG_TEXT);
        CHECK(litryn_svg_read(litryn_allocator_system(), (const unsigned char *)doc, strlen(doc),
                              MEMORY, LITRYN_SVG_ITEMS, true, &d,
                              &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
              why == LITRYN_SVG_TEXT);
        const char *at = strstr(doc, refused[k].at);
        if (d.refused_at != (size_t)(at - doc))
        {
            fprintf(stderr, "text refusal %zu at %zu, not %zu\n", k, d.refused_at,
                    (size_t)(at - doc));
        }
        CHECK(at && d.refused_at == (size_t)(at - doc));
    }
    CHECK(text(DOC("<text font-size=\"2em\">a</text>")) == LITRYN_SVG_UNSUPPORTED);
    CHECK(text(DOC("<text font-weight=\"heavy\">a</text>")) == LITRYN_SVG_MALFORMED);
    CHECK(text(DOC("<text><a><tspan x=\"1\" y=\"1\">a</tspan></a></text>")) ==
          LITRYN_SVG_UNSUPPORTED);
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
                    e[at] = (unsigned char)(v % 4 == 1   ? w >> 8
                                            : v % 4 == 2 ? e[at] ^ (1u << (w % 8))
                                                         : marks[(w >> 8) % (sizeof(marks) - 1)]);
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

/* An `svg` element and `levels` groups in it, the innermost holding a circle: 62 groups put the
 * circle SVG_DEPTH elements deep, which reads in the stack a test has (docs/VALIDATION.md
 * "Stack"), and one more is past the reader's bounds. */
static litryn_svg_refusal nested(size_t levels)
{
    static char svg[4096];
    size_t at = (size_t)snprintf(svg, sizeof(svg),
                                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" "
                                 "height=\"10\">");
    for (size_t k = 0; k < levels; ++k)
    {
        at += (size_t)snprintf(svg + at, sizeof(svg) - at, "<g>");
    }
    at += (size_t)snprintf(svg + at, sizeof(svg) - at, "<circle r=\"1\"/>");
    for (size_t k = 0; k < levels; ++k)
    {
        at += (size_t)snprintf(svg + at, sizeof(svg) - at, "</g>");
    }
    snprintf(svg + at, sizeof(svg) - at, "</svg>");
    return text(svg);
}

static void nesting(void)
{
    CHECK(nested(62) == LITRYN_SVG_ADMITTED);
    CHECK(nested(63) == LITRYN_SVG_BOUND);
}

int main(void)
{
    fixtures();
    nesting();
    sizes();
    parsers();
    xml();
    refusals();
    percentages();
    viewports_and_uses();
    text_runs();
    text_places();
    text_paths();
    text_fits();
    text_gradients();
    elliptic_gradients();
    text_decorations();
    bounds();
    corruptions();
    puts("PASS svg: shapes, every path command and arcs, transforms, gradients, clips, the "
         "viewport, nested viewports, uses, text runs, sizes, styles, percentages and exporters' "
         "files read; "
         "scripts, references, "
         "embeds, "
         "effects, style sheets, animation, text beyond runs, what is not drawn, malformed XML and "
         "the "
         "bounds refused; memory, allocation failure and random corruption refused or read in "
         "bounds");
    return 0;
}
