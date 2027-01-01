#ifndef LITRYN_LAYOUT_CHECKS_H
#define LITRYN_LAYOUT_CHECKS_H
/* What a reader would call wrong on a page of text, read from where its words and lines stand and
 * from no rule of how they come to stand there: two lines over one another, a line outside its
 * column or over an object the text goes around, lines out of their order, text shown twice or not
 * at all.
 *
 * A word is the letters of a line between two spaces, as high as a small letter (its baseline and
 * two fifths of its size above it), so that lines set close are no fault; a line's room is its
 * block extent over its advance, but for what hangs in the margins. A line moved from its place by
 * its paragraph's `nudge` is read where the flow gave it one, an overfull one as far as its measure
 * goes: not at all where its indent leaves it none of its column. A line on a path is left out: it
 * has no place in a column. */
#include "native_layout_inputs.h"
#include "native_presentation.h"
#include "native_scene.h"
#include "publishing_text.h"
#include "test.h"
#include "text_display.h"
#include "turn_map.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum standing_fault
{
    STANDING_WORDS,    /* Words of two lines over one another, */
    STANDING_ROOMS,    /* or their rooms. */
    STANDING_OUTSIDE,  /* A line's words, or its room, outside its column or lane, */
    STANDING_OVER,     /* or over an object its text goes around. */
    STANDING_DISORDER, /* A line above one that comes before it in the text. */
    STANDING_TWICE,    /* A line shown in two places, */
    STANDING_NOWHERE,  /* or in none, of a text not said to be overset. */
    STANDING_LEFT_OUT, /* Text between two lines and in neither, or in both. */
    STANDING_FAULTS
} standing_fault;

/* A line of the page read, or a table's repeated row line it shows again, where the flow set it. */
typedef struct standing_line
{
    litryn_glyph_geometry_line is;
    litryn_line_box within, column; /* Its lane's or its stretch's, and its column's. */
    litryn_layout_unit left, right; /* Where its measure ends. */
    litryn_layout_unit by[2];       /* From where its letters are painted. */
    size_t frame;                   /* Where it is shown. */
    bool edge, marker;              /* Of an object at its column's top or bottom; a list's. */
} standing_line;

/* A word, or a line's room. */
typedef struct standing_box
{
    litryn_layout_unit at[4]; /* Left, top, right, bottom. */
    size_t line;              /* Among the page's. */
    bool room;
} standing_box;

typedef struct standing
{
    const char *name;
    size_t story;
    const litryn_native_presentation *text;
    const litryn_publishing *graph; /* As the text sees it; NULL: it goes around nothing. */
    litryn_text_display_view d;
    litryn_line_compose_line_reader composed;
    litryn_vector lines; /* standing_line of the page read: its own, then what it repeats. */
    litryn_vector boxes; /* standing_box of those. */
    size_t counts[STANDING_FAULTS];
} standing;

/* Half a point: what two boxes share, or one stands out, unseen. */
#define STANDING_SLACK (LITRYN_LAYOUT_ONE_INCH / 144)

static litryn_layout_unit standing_least(litryn_layout_unit a, litryn_layout_unit b)
{
    return a < b ? a : b;
}

static litryn_layout_unit standing_most(litryn_layout_unit a, litryn_layout_unit b)
{
    return a > b ? a : b;
}

/* Whether two stretches share more than half a point. */
static bool standing_share(litryn_layout_unit from, litryn_layout_unit to, litryn_layout_unit least,
                           litryn_layout_unit most)
{
    return standing_least(to, most) - standing_most(from, least) > STANDING_SLACK;
}

/* Counts a fault of line `a`, with `b` where it is one of two, and tells the first of its kind. */
static void standing_wrong(standing *s, standing_fault kind, const char *what,
                           const standing_line *a, const standing_line *b)
{
    if (s->counts[kind]++)
    {
        return;
    }
    fprintf(stderr, "%s: text %zu, page %zu: %s:", s->name, s->story, a->is.page + 1, what);
    for (const standing_line *x = a; x; x = x == a ? b : NULL)
    {
        const litryn_line_compose_line c =
            litryn_line_compose_line_at(s->d.composition, x->is.composition_line);
        size_t n = 0;
        const unsigned char *text =
            c.display_length ? litryn_text_display_text(&s->d, c.display_start, &n) : NULL;
        n = n < c.display_length ? n : c.display_length;
        fprintf(stderr, "%s \"%.*s\" (paragraph %zu, %.3fin down)", x == a ? "" : " and",
                n < 40 ? (int)n : 40, text ? (const char *)text : "", x->is.paragraph,
                ldexp((double)x->is.baseline, -32));
    }
    fprintf(stderr, "\n");
}

/* Reads display line `l`: where the flow set it, or, `again`, where a repeated row shows it. */
static void standing_read(standing *s, size_t l, const litryn_native_table_repeat *again)
{
    standing_line x = {.is = litryn_text_display_line_at(&s->d, l),
                       .within = litryn_text_display_line_box(&s->d, l),
                       .column = litryn_text_display_line_column(&s->d, l)};
    const litryn_line_compose_line c =
        litryn_line_compose_read_line(&s->composed, x.is.composition_line);
    const litryn_paragraph_inputs *p =
        s->text->inputs ? litryn_layout_inputs_at(s->text->inputs, x.is.paragraph) : NULL;
    if (x.is.turned && !(p && p->cell_turn))
    {
        return; /* On a path. */
    }
    x.edge = p && p->anchor;
    x.marker = p && p->hanging_end;
    x.frame = again ? litryn_text_display_line_column(&s->d, again->anchor).frame : x.column.frame;
    x.by[0] = (again ? again->inline_offset : 0) - x.is.nudge[0];
    x.by[1] = (again ? again->block_offset : 0) - x.is.nudge[1];
    x.is.block_start += x.by[1];
    x.is.baseline += x.by[1];
    x.is.block_end += x.by[1];
    x.within.left += x.by[0];
    x.within.right += x.by[0];
    x.within.top += x.by[1];
    x.within.bottom += x.by[1];
    const litryn_layout_unit over =
        standing_most(x.is.logical_inline_advance - c.max_inline_advance, 0);
    x.left = x.is.inline_origin + x.by[0] + (x.is.right_to_left ? over : 0);
    x.right = x.is.inline_origin + x.by[0] + x.is.logical_inline_advance -
              (x.is.right_to_left ? 0 : over);
    CHECK(litryn_vector_push(&s->lines, &x, sizeof(x)) == LITRYN_OK);
}

/* Whether a cluster's text shows nothing: controls and spaces. */
static bool standing_blank(const unsigned char *t, size_t n)
{
    for (size_t i = 0; i < n;)
    {
        if (t[i] <= ' ')
        {
            ++i;
        }
        else if (i + 1 < n && t[i] == 0xc2 && (t[i + 1] == 0xa0 || t[i + 1] == 0xad))
        {
            i += 2; /* No-break space and soft hyphen. */
        }
        else if (i + 2 < n && t[i] == 0xe2 && t[i + 1] == 0x80 &&
                 (t[i + 2] <= 0x8f || t[i + 2] == 0xa8 || t[i + 2] == 0xaf))
        {
            i += 3; /* U+2000 to U+200F, U+2028 and U+202F. */
        }
        else
        {
            return false;
        }
    }
    return true;
}

/* The box of a cluster's letters where line `x` stands; false where it shows none. Letters turned
 * with their cell have one each, `*turned`. */
static bool standing_letters(const standing *s, const standing_line *x, size_t k,
                             litryn_layout_unit at[4], bool *turned)
{
    const litryn_text_display_page_records *r = litryn_text_display_records_at(&s->d, x->is.page);
    const litryn_text_display_cluster c =
        litryn_text_display_page_cluster(r, x->is.first_cluster - r->first_cluster + k);
    size_t n = 0;
    const unsigned char *text =
        c.text_length ? litryn_text_display_text(&s->d, c.text_start, &n) : NULL;
    if (!c.geometry.glyph_count || c.geometry.suppressed || !text ||
        standing_blank(text, c.text_length))
    {
        return false;
    }
    const litryn_text_draw g =
        litryn_text_display_page_draw(r, c.geometry.first_glyph - r->first_draw);
    const litryn_layout_unit size = r->styles[g.style - r->first_style].materialized_size;
    litryn_glyph_turn turn;
    *turned = litryn_text_display_cluster_turn(r, &c, &turn);
    at[3] = *turned ? x->is.baseline - x->by[1] : g.geometry.block_origin;
    at[1] = at[3] - size * 2 / 5;
    at[0] = standing_least(c.geometry.inline_start, c.geometry.inline_end);
    at[2] = standing_most(c.geometry.inline_start, c.geometry.inline_end);
    if (*turned)
    {
        CHECK(litryn_turn_bounds(turn.axes, turn.place, turn.anchor, at[0], at[1], at[2], at[3],
                                 at) == LITRYN_OK);
    }
    for (unsigned e = 0; e < 4; ++e)
    {
        at[e] += x->by[e & 1u];
    }
    if (!*turned)
    {
        at[0] = standing_most(at[0], x->left - x->is.left_protrusion);
        at[2] = standing_least(at[2], x->right + x->is.right_protrusion);
    }
    return at[2] - at[0] > STANDING_SLACK;
}

/* The words of the page's line `l`, and its room. */
static void standing_boxes(standing *s, size_t l)
{
    const standing_line *x = (const standing_line *)s->lines.data + l;
    standing_box word = {.line = l};
    bool open = false;
    for (size_t k = 0; k < x->is.cluster_count; ++k)
    {
        litryn_layout_unit at[4];
        bool turned = false;
        const bool shown = standing_letters(s, x, k, at, &turned);
        if (open && shown && !turned && at[1] == word.at[1] && at[3] == word.at[3])
        {
            word.at[0] = standing_least(word.at[0], at[0]);
            word.at[2] = standing_most(word.at[2], at[2]);
            continue;
        }
        if (open)
        {
            CHECK(litryn_vector_push(&s->boxes, &word, sizeof(word)) == LITRYN_OK);
        }
        if (shown)
        {
            memcpy(word.at, at, sizeof(word.at));
        }
        open = shown;
    }
    if (open)
    {
        CHECK(litryn_vector_push(&s->boxes, &word, sizeof(word)) == LITRYN_OK);
    }
    const standing_box room = {.at = {x->left + x->is.left_protrusion, x->is.block_start,
                                      x->right - x->is.right_protrusion, x->is.block_end},
                               .line = l,
                               .room = true};
    if (!x->is.turned && room.at[1] < room.at[3] && room.at[2] - room.at[0] > STANDING_SLACK)
    {
        CHECK(litryn_vector_push(&s->boxes, &room, sizeof(room)) == LITRYN_OK);
    }
}

/* What each of the page's `own` lines shows stands in its lane, or its stretch, of its column. A
 * room may start above its column's top: a first line stands by its letters. A list's marker takes
 * no room and hangs before its item's text, into the margin where the indent is narrower. */
static void standing_inside(standing *s, size_t own)
{
    const standing_line *lines = s->lines.data;
    const standing_box *b = s->boxes.data;
    for (size_t i = 0; i < s->boxes.length; ++i)
    {
        const standing_line *x = &lines[b[i].line];
        const litryn_layout_unit left = b[i].at[0] + (b[i].room ? 0 : x->is.left_protrusion);
        const litryn_layout_unit right = b[i].at[2] - (b[i].room ? 0 : x->is.right_protrusion);

        const struct
        {
            const char *side;
            litryn_layout_unit by;
        } out[] = {{"left of", x->marker ? 0 : x->within.left - left},
                   {"right of", x->marker ? 0 : right - x->within.right},
                   {"above", b[i].room ? 0 : x->within.top - b[i].at[1]},
                   {"below", b[i].at[3] - x->within.bottom}};

        for (size_t e = 0; b[i].line < own && e < 4; ++e)
        {
            if (out[e].by > STANDING_SLACK)
            {
                char what[80];
                snprintf(what, sizeof(what), "a line's %s %.2fpt %s its column",
                         b[i].room ? "room stands" : "words stand",
                         ldexp((double)out[e].by * 72, -32), out[e].side);
                standing_wrong(s, STANDING_OUTSIDE, what, x, NULL);
            }
        }
    }
}

static int standing_order(const void *a, const void *b)
{
    const standing_box *x = a;
    const standing_box *y = b;
    return (x->at[1] > y->at[1]) - (x->at[1] < y->at[1]);
}

static bool standing_same_column(const litryn_line_box *a, const litryn_line_box *b)
{
    return a->frame == b->frame && a->left == b->left && a->top == b->top;
}

/* Whether one of two lines is a list's marker, of another column than the other: where its item's
 * indent is narrower than it, it hangs outside its own (LANGUAGE "Lists"), and may reach a word of
 * the one beside it. */
static bool standing_hung(const standing_line *a, const standing_line *b)
{
    return (a->marker || b->marker) && !standing_same_column(&a->column, &b->column);
}

/* No word of a page, and no line's room, stands over another line's of its frame. */
static void standing_apart(standing *s)
{
    const standing_line *lines = s->lines.data;
    standing_box *b = s->boxes.data;
    if (s->boxes.length)
    {
        qsort(b, s->boxes.length, sizeof(*b), standing_order);
    }
    for (size_t i = 0; i < s->boxes.length; ++i)
    {
        for (size_t k = i + 1; k < s->boxes.length && b[k].at[1] < b[i].at[3]; ++k)
        {
            if (b[i].room == b[k].room && b[i].line != b[k].line &&
                lines[b[i].line].frame == lines[b[k].line].frame &&
                !standing_hung(&lines[b[i].line], &lines[b[k].line]) &&
                standing_share(b[i].at[0], b[i].at[2], b[k].at[0], b[k].at[2]) &&
                standing_share(b[i].at[1], b[i].at[3], b[k].at[1], b[k].at[3]))
            {
                standing_wrong(s, b[i].room ? STANDING_ROOMS : STANDING_WORDS,
                               b[i].room ? "two lines take the same room"
                                         : "words stand over one another",
                               &lines[b[i].line], &lines[b[k].line]);
            }
        }
    }
}

/* Of the page's `own` lines in one column, one that stands over another comes before it in the
 * text. */
static void standing_ordered(standing *s, size_t own)
{
    const standing_line *x = s->lines.data;
    for (size_t i = 0; i < own; ++i)
    {
        for (size_t k = i + 1; k < own; ++k)
        {
            const litryn_layout_unit down = x[k].is.baseline - x[i].is.baseline;
            const bool first = x[i].is.composition_line < x[k].is.composition_line;
            if (down && first != (down > 0) && standing_same_column(&x[i].column, &x[k].column) &&
                standing_share(x[i].left, x[i].right, x[k].left, x[k].right) && !x[i].is.turned &&
                !x[k].is.turned && !x[i].edge && !x[k].edge)
            {
                standing_wrong(s, STANDING_DISORDER, "lines stand out of their order",
                               &x[first ? i : k], &x[first ? k : i]);
            }
        }
    }
}

/* What the objects the text goes around leave no room for in column `column` of `frame`, those of
 * the page and those written in the text: litryn_publishing_wrap_block, in its coordinates. An
 * outline's (`wrap: outline`) is not read. */
static void standing_blocks(const standing *s, size_t frame, size_t column, size_t page,
                            litryn_vector *out)
{
    const litryn_text_layout_object *o = s->text->objects.data;
    size_t count = 0;
    CHECK(litryn_publishing_wraps(s->graph, frame, column, NULL, 0, &count) == LITRYN_OK &&
          litryn_vector_reserve(out, count + s->text->objects.length) == LITRYN_OK);
    litryn_publishing_wrap_block *blocks = out->data;
    CHECK(litryn_publishing_wraps(s->graph, frame, column, blocks, count, &count) == LITRYN_OK);
    for (size_t k = 0; k < s->text->objects.length; ++k)
    {
        bool makes = false;
        if (o[k].page == page && o[k].wrap.kind != LITRYN_PUBLISHING_WRAP_NONE)
        {
            CHECK(litryn_publishing_wrap_box(s->graph, o[k].frame, o[k].box, &o[k].wrap, frame,
                                             column, &blocks[count], &makes) == LITRYN_OK);
        }
        count += makes;
    }
    out->length = count;
}

/* None of the page's `own` lines stands over an object its text goes around. A footnote area goes
 * around none: it starts below its column's top. */
static void standing_around(standing *s, size_t own)
{
    litryn_vector blocks;
    CHECK(litryn_vector_init(&blocks, litryn_allocator_system(),
                             sizeof(litryn_publishing_wrap_block),
                             _Alignof(litryn_publishing_wrap_block)) == LITRYN_OK);
    litryn_publishing_column_box box = {.frame = SIZE_MAX};
    const standing_line *x = s->lines.data;
    for (const standing_line *end = x + own; x < end; ++x)
    {
        const size_t frame = x->column.frame;
        const litryn_publishing_frame_view of = litryn_publishing_frame_at(s->graph, frame);
        for (size_t c = 0; (box.frame != frame || box.left != x->column.left) &&
                           c < (of.definition ? of.definition->columns : 0);
             ++c)
        {
            CHECK(litryn_publishing_column_materialize(s->graph, frame, c, &box) == LITRYN_OK);
            standing_blocks(s, frame, c, x->is.page, &blocks);
        }
        const bool reached = box.frame == frame && box.left == x->column.left &&
                             box.top == x->column.top && x->is.cluster_count && !x->is.turned;
        const litryn_layout_unit top = x->is.block_start - box.top;
        const litryn_layout_unit bottom = x->is.block_end - box.top;
        const litryn_publishing_wrap_block *b = blocks.data;
        for (size_t k = 0; reached && k < blocks.length; ++k)
        {
            if (standing_share(top, bottom, b[k].top, b[k].column ? INT64_MAX : b[k].bottom) &&
                standing_share(x->left + x->is.left_protrusion - box.left,
                               x->right - x->is.right_protrusion - box.left, b[k].left, b[k].right))
            {
                standing_wrong(s, STANDING_OVER, "a line stands over an object", x, NULL);
            }
        }
    }
    litryn_vector_destroy(&blocks);
}

/* Every line of the text once, or not at all where the text is said to be overset, and every byte
 * of a paragraph in one line. */
static void standing_once(standing *s)
{
    const size_t count = s->d.composition->line_count;
    bool *seen = calloc(count + 1, 1);
    CHECK(seen);
    for (size_t l = 0; l < s->d.line_count; ++l)
    {
        const size_t c = litryn_text_display_line_composition_line(&s->d, l);
        CHECK(c < count);
        if (seen[c])
        {
            const standing_line x = {.is = litryn_text_display_line_at(&s->d, l)};
            standing_wrong(s, STANDING_TWICE, "a line stands in two places", &x, NULL);
        }
        seen[c] = true;
    }
    litryn_line_compose_line last = {.end = LITRYN_LINEFLOW_PARAGRAPH_END, .paragraph = SIZE_MAX};
    for (size_t c = 0; c < count; ++c)
    {
        const litryn_line_compose_line line = litryn_line_compose_read_line(&s->composed, c);
        const bool goes_on = last.end != LITRYN_LINEFLOW_PARAGRAPH_END;
        const bool follows = goes_on ? line.paragraph == last.paragraph &&
                                           line.logical_start == last.consumed_boundary
                                     : line.paragraph == last.paragraph + 1;
        if (!follows && !s->counts[STANDING_LEFT_OUT]++)
        {
            fprintf(stderr, "%s: text %zu: line %zu does not go on where the last one ended\n",
                    s->name, s->story, c);
        }
        if (!seen[c] && !s->d.overset && !s->counts[STANDING_NOWHERE]++)
        {
            fprintf(stderr, "%s: text %zu: line %zu of %zu stands nowhere\n", s->name, s->story, c,
                    count);
        }
        last = line;
    }
    s->counts[STANDING_LEFT_OUT] += last.paragraph + 1 != s->d.composition->paragraph_count;
    free(seen);
}

/* The faults of one text, the first of each kind told on the error output. */
static size_t text_faults(const char *name, size_t story, const litryn_native_presentation *text,
                          const litryn_publishing *graph)
{
    standing s = {.name = name, .story = story, .text = text, .graph = graph};
    CHECK(text &&
          litryn_text_display_get(litryn_render_frame_display(text->frame), &s.d) == LITRYN_OK);
    if (!s.d.framed || !s.d.line_count)
    {
        return 0;
    }
    s.composed = litryn_line_compose_lines_read(s.d.composition);
    CHECK(litryn_vector_init(&s.lines, litryn_allocator_system(), sizeof(standing_line),
                             _Alignof(standing_line)) == LITRYN_OK &&
          litryn_vector_init(&s.boxes, litryn_allocator_system(), sizeof(standing_box),
                             _Alignof(standing_box)) == LITRYN_OK);
    const litryn_native_table_repeat *again = text->table_repeats.data;
    for (size_t p = 0; p < s.d.page_count; ++p)
    {
        if (!litryn_text_display_page_exact(&s.d, p))
        {
            continue;
        }
        litryn_vector_clear(&s.lines);
        litryn_vector_clear(&s.boxes);
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&s.d, p);
        for (size_t l = page.first_line; l < page.first_line + page.line_count; ++l)
        {
            standing_read(&s, l, NULL);
        }
        const size_t own = s.lines.length;
        for (size_t k = 0; k < text->table_repeats.length; ++k)
        {
            if (again[k].page.own == p &&
                litryn_text_display_page_exact(&s.d,
                                               litryn_text_display_line_page(&s.d, again[k].line)))
            {
                standing_read(&s, again[k].line, &again[k]);
            }
        }
        for (size_t l = 0; l < s.lines.length; ++l)
        {
            standing_boxes(&s, l);
        }
        standing_inside(&s, own);
        standing_apart(&s);
        standing_ordered(&s, own);
        if (graph)
        {
            standing_around(&s, own);
        }
    }
    standing_once(&s);
    litryn_vector_destroy(&s.boxes);
    litryn_vector_destroy(&s.lines);
    size_t faults = 0;
    for (size_t k = 0; k < STANDING_FAULTS; ++k)
    {
        faults += s.counts[k];
    }
    return faults;
}

/* The faults of every text of a scene; `graph` the document's, NULL where its texts go around
 * nothing. */
static size_t scene_faults(const char *name, const litryn_native_scene *scene,
                           const litryn_publishing *graph)
{
    size_t faults = 0;
    const litryn_native_presentation *text = NULL;
    for (size_t story = 0; litryn_native_scene_child(scene, story, &text) == LITRYN_OK; ++story)
    {
        litryn_publishing *own = NULL;
        CHECK(!graph || litryn_publishing_text_view(litryn_allocator_system(), graph, story,
                                                    litryn_native_scene_stand(scene, story),
                                                    &own) == LITRYN_OK);
        faults += text_faults(name, story, text, own);
        litryn_publishing_destroy(own);
    }
    return faults;
}
#endif
