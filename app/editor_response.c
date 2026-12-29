#include "editor_response.h"
#include "editor_protocol.h"

#include <string.h>

static void encode(unsigned char *p, size_t n, litryn_u64 value)
{
    for (size_t i = n; i > 0; --i)
    {
        p[i - 1] = (unsigned char)(value & 255);
        value >>= 8;
    }
}

/* A graph record is its names, then its fixed-size words: exact native rationals and graph
 * indices. No source handles, allocation addresses, editing capabilities or C padding cross the
 * wire. A name (EDITOR_APP "Names") is its byte length as a u64, then its bytes zero padded to a
 * multiple of eight, whole however long. */
/* A name's `length` bytes, none zero (EDITOR_APP "Names"). */
static bool write_bytes(litryn_editor_write_fn write, void *user, const char *name, size_t length)
{
    static const unsigned char zero[8] = {0};
    unsigned char prefix[8];
    encode(prefix, 8, length);
    const size_t pad = (8 - length % 8) % 8;
    return write(user, prefix, 8) && (!length || write(user, name, length)) &&
           (!pad || write(user, zero, pad));
}

static bool write_name(litryn_editor_write_fn write, void *user, const char *name)
{
    return write_bytes(write, user, name, strlen(name));
}

static bool add_length(void *user, const void *bytes, size_t length)
{
    (void)bytes;
    *(size_t *)user += length;
    return true;
}

/* What a shared value spells, written as a name is, whole whatever its length. */
static bool write_value(litryn_editor_write_fn write, void *user, const litryn_stop_table *stops,
                        const litryn_publishing_value *v)
{
    static const unsigned char zero[8] = {0};
    unsigned char prefix[8];
    size_t length = 0;
    (void)litryn_publishing_value_write(stops, v, add_length, &length);
    encode(prefix, 8, length);
    const size_t pad = (8 - length % 8) % 8;
    return write(user, prefix, 8) && litryn_publishing_value_write(stops, v, write, user) &&
           (!pad || write(user, zero, pad));
}

static void rational(unsigned char *out, litryn_quantity_rational value)
{
    encode(out, 8, value.numerator);
    encode(out + 8, 8, value.denominator);
    encode(out + 16, 8, value.negative);
}

static void quantity(unsigned char *out, litryn_quantity_length length)
{
    rational(out, length.absolute);
}

/* Graphic or image rows on the wire: every paged one. */
static size_t placed_rows(const litryn_publishing_view *view, bool graphics)
{
    size_t rows = 0;
    const size_t count = graphics ? view->graphic_count : view->image_count;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t page = graphics ? view->graphics[i].page : view->images[i].page;
        /* An artwork's rows paint only through its uses. */
        rows += page != SIZE_MAX;
    }
    return rows;
}

/* Declared outlines, the ones a clip can name. A geometry call written in place has no id. */
static size_t named_shapes(const litryn_publishing_view *view)
{
    size_t count = 0;
    for (size_t i = 0; i < view->shape_count; ++i)
    {
        count += view->shapes[i].id[0] != 0;
    }
    return count;
}

/* A graphic's or image's row on the wire: its place among the paged objects of its kind,
 * counted, so no table bounds how many a publication has. */
static size_t object_row(const litryn_publishing_view *view, bool graphic, size_t object)
{
    size_t row = 0;
    const size_t count = graphic ? view->graphic_count : view->image_count;
    /* An object without a row of its own: an artwork's. */
    if (object >= count ||
        (graphic ? view->graphics[object].page == SIZE_MAX : view->images[object].page == SIZE_MAX))
    {
        return 0;
    }
    for (size_t i = 0; i < object && i < count; ++i)
    {
        const size_t page = graphic ? view->graphics[i].page : view->images[i].page;
        row += page != SIZE_MAX;
    }
    return row;
}

/* The declared artwork owner row `owner` draws: itself, or the one an instance is of. */
static litryn_u64 declared_artwork(const litryn_publishing_view *view, size_t owner)
{
    if (owner >= view->owner_count || !view->owners[owner].instance)
    {
        return owner;
    }
    for (size_t i = 0; i < view->owner_count; ++i)
    {
        if (view->owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !view->owners[i].instance &&
            !strcmp(view->owners[i].id, view->owners[owner].id))
        {
            return i;
        }
    }
    return owner;
}

enum
{
    IDENTITY_FIELDS = 6
};

/* The identity section's fields: title, author, description, keywords, the CMYK profile, then
 * the hyphenation exceptions as the view keeps them (each language's tag and words, each
 * NUL-terminated, its list ended by an empty one). */
static void identity_fields(const litryn_publishing_view *view, const char *fields[IDENTITY_FIELDS],
                            size_t length[IDENTITY_FIELDS])
{
    for (size_t i = 0; i < 4; ++i)
    {
        fields[i] = view->identity[i];
        length[i] = view->identity_length[i];
    }
    fields[4] = view->cmyk_profile;
    length[4] = strlen(view->cmyk_profile);
    fields[5] = (const char *)view->hyphenate_exceptions;
    length[5] = view->hyphenate_exceptions_length;
}

/* A graph origin as this source's bytes: one in a file the document includes (LANGUAGE §7)
 * has no range here, so it goes out empty; the problem list locates it at its \\include. */
static litryn_u64 own_start(litryn_authored_origin o)
{
    return o.source_entry ? 0 : o.start;
}

static litryn_u64 own_length(litryn_authored_origin o)
{
    return o.source_entry ? 0 : o.length;
}

/* What a style writes, as written (LANGUAGE §6): bit k of the first word when it writes
 * character property k, then the source span (start, length) of the value of each paragraph
 * field, each character property and each paragraph box property it writes. A value it does not
 * write, a library's (whose origins are its \\use) and another file's go out empty. */
static void style_values(unsigned char *out, const litryn_publishing_style *style)
{
    _Static_assert(152 + 8 + 8 + 16 +
                           16 * ((size_t)LITRYN_PUBLISHING_PARAGRAPH_FIELDS +
                                 (size_t)LITRYN_PRESENTATION_PROPERTY_COUNT +
                                 (size_t)LITRYN_PUBLISHING_BOX_PROPERTIES) ==
                       LITRYN_APP_RECORD_PUBLISHING_STYLE,
                   "the style record ends with its values, name count and declaration");
    encode(out, 8, style->property_specified);
    unsigned char *at = out + 8;
    const bool own = !style->library;
    for (size_t k = 0; k < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++k, at += 16)
    {
        const bool written = own && (style->paragraph.specified & (1u << k));
        encode(at, 8, written ? own_start(style->paragraph_values[k]) : 0);
        encode(at + 8, 8, written ? own_length(style->paragraph_values[k]) : 0);
    }
    for (size_t k = 0; k < LITRYN_PRESENTATION_PROPERTY_COUNT; ++k, at += 16)
    {
        const bool written = own && (style->property_specified & (1u << k));
        encode(at, 8, written ? own_start(style->property_values[k]) : 0);
        encode(at + 8, 8, written ? own_length(style->property_values[k]) : 0);
    }
    for (size_t k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k, at += 16)
    {
        const bool written = own && (style->box_specified & (1u << k));
        encode(at, 8, written ? own_start(style->box_values[k]) : 0);
        encode(at + 8, 8, written ? own_length(style->box_values[k]) : 0);
    }
    /* Zero means unknown. A complete scan counts from one for the name being declared. */
    encode(at, 8, own && style->references_known ? style->name_references + 1 : 0);
    at += 8;
    /* Show the declaration itself, never a library's use or another file's bytes. */
    encode(at, 8, own ? own_start(style->declaration) : 0);
    encode(at + 8, 8, own ? own_length(style->declaration) : 0);
}

/* One `header:` or `footer:` as written (LANGUAGE "Headers and footers"), when this file writes
 * it: its owner (0 the document, 1 a paginate, 2 a page) and that one's row, the field (0 header,
 * 1 footer), the value's span, then by slot (the value, first, left, right, rest) its kind
 * (litryn_publishing_margin_kind) and its text's span; then each slot's text as a name, empty for
 * another. With `write` NULL it only counts. */
static bool write_margin(const litryn_publishing_margin_written *m, litryn_u64 owner,
                         litryn_u64 row, litryn_u64 field, litryn_editor_write_fn write, void *user,
                         unsigned char *record, litryn_u64 *count)
{
    if (!own_length(m->value))
    {
        return true;
    }
    ++*count;
    if (!write)
    {
        return true;
    }
    _Static_assert(8 * (5 + 3 * LITRYN_PUBLISHING_MARGIN_SLOTS) ==
                       LITRYN_APP_RECORD_PUBLISHING_MARGIN,
                   "a margin record holds its slots");
    const litryn_u64 head[] = {owner, row, field, own_start(m->value), own_length(m->value)};
    for (size_t i = 0; i < 5; ++i)
    {
        encode(record + 8 * i, 8, head[i]);
    }
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        encode(record + 40 + 24 * k, 8, m->kinds[k]);
        encode(record + 48 + 24 * k, 8, own_start(m->texts[k]));
        encode(record + 56 + 24 * k, 8, own_length(m->texts[k]));
    }
    if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_MARGIN))
    {
        return false;
    }
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        if (!write_name(write, user, m->spelled[k] ? m->spelled[k] : ""))
        {
            return false;
        }
    }
    return true;
}

/* Every header and footer written: their count, then each (write_margin). */
static bool write_margins(const litryn_publishing_view *view, litryn_editor_write_fn write,
                          void *user, unsigned char *record)
{
    for (int pass = 0; pass < 2; ++pass)
    {
        litryn_u64 count = 0;
        const litryn_editor_write_fn to = pass ? write : NULL;
        bool ok = true;
        for (unsigned f = 0; ok && f < 2; ++f)
        {
            ok = write_margin(&view->document_margins[f], 0, 0, f, to, user, record, &count);
            for (size_t i = 0; ok && i < view->sequence_count; ++i)
            {
                ok = write_margin(&view->sequences[i].margin_written[f], 1, i, f, to, user, record,
                                  &count);
            }
            for (size_t i = 0; ok && i < view->page_count; ++i)
            {
                ok = write_margin(
                    &litryn_publishing_page_definition_at(view->order, i)->margin_written[f], 2, i,
                    f, to, user, record, &count);
            }
        }
        if (!ok)
        {
            return false;
        }
        if (!pass)
        {
            encode(record, 8, count);
            if (!write(user, record, 8))
            {
                return false;
            }
        }
    }
    return true;
}

/* The commands `manifest` declares, each as `library`, "" for the document, its name, its inputs'
 * count and then their names. */
static bool write_declared(const char *library, const litryn_command_manifest *manifest,
                           litryn_editor_write_fn write, void *user)
{
    for (size_t i = 0; i < litryn_command_manifest_count(manifest); ++i)
    {
        litryn_command_manifest_entry e;
        unsigned char count[8];
        if (litryn_command_manifest_entry_at(manifest, i, &e) != LITRYN_OK ||
            !write_name(write, user, library) ||
            !write_bytes(write, user, (const char *)e.id.data, e.id.length))
        {
            return false;
        }
        /* The body a call attaches is no input to name. */
        const size_t fields = litryn_command_signature_count(e.signature);
        const size_t body = e.takes != LITRYN_COMMAND_TAKES_NONE;
        encode(count, 8, fields - body);
        if (!write(user, count, 8))
        {
            return false;
        }
        for (size_t k = 0; k < fields; ++k)
        {
            litryn_command_field field;
            if (litryn_command_signature_field(e.signature, k, &field) != LITRYN_OK ||
                (!field.ordered &&
                 !write_bytes(write, user, (const char *)field.name.data, field.name.length)))
            {
                return false;
            }
        }
    }
    return true;
}

/* The commands the document and then the libraries it uses declare: their count, then each. */
static bool write_commands(const litryn_publishing *graph, const litryn_publishing_view *view,
                           litryn_editor_write_fn write, void *user, unsigned char *record)
{
    size_t count = 0;
    for (size_t k = 0; k <= view->use_count; ++k)
    {
        count += litryn_command_manifest_count(litryn_publishing_commands(graph, k));
    }
    encode(record, 8, count);
    bool ok = write(user, record, 8);
    for (size_t k = 0; ok && k <= view->use_count; ++k)
    {
        ok = write_declared(k ? view->uses[k - 1].library : "",
                            litryn_publishing_commands(graph, k), write, user);
    }
    return ok;
}

static bool write_publishing(const litryn_publishing_report *graph,
                             const litryn_publishing_view *view, litryn_editor_write_fn write,
                             void *user)
{
    _Static_assert(LITRYN_APP_RECORD_PUBLISHING_STYLE > LITRYN_APP_RECORD_PUBLISHING_NODE,
                   "the style record is the longest");
    unsigned char record[LITRYN_APP_RECORD_PUBLISHING_STYLE] = {0};
    const size_t generated = view->generated_frame_count;
    const litryn_u64 header[] = {LITRYN_PUBLISHING_VERSION, graph->outcome,
                                 own_start(graph->origin),  own_length(graph->origin),
                                 view->page_count,          view->single_story_count,
                                 view->source_frame_count,  view->style_count,
                                 view->furniture_count,     view->copy_count,
                                 placed_rows(view, true),   placed_rows(view, false),
                                 view->sequence_count,      generated,
                                 view->owner_count,         view->node_count,
                                 view->layer_count,         named_shapes(view),
                                 view->value_count,         view->value_binding_count,
                                 view->font_count};
    for (size_t i = 0; i < sizeof(header) / sizeof(header[0]); ++i)
    {
        encode(record + i * 8, 8, header[i]);
    }
    if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_HEADER))
    {
        return false;
    }
    for (size_t i = 0; i < view->page_count; ++i)
    {
        const litryn_publishing_page_view page_place = litryn_publishing_page_at(view->order, i);
        const litryn_publishing_page *page = page_place.definition;
        /* Its producer's numbering as written (LANGUAGE §7). */
        const litryn_publishing_numbering *numbering =
            page->sequence == SIZE_MAX ? &page->numbering
                                       : &view->sequences[page->sequence].numbering;
        /* Its id, its label and a format's prefix, each whole however long. */
        if (!write_name(write, user, page_place.id) || !write_name(write, user, page_place.label) ||
            !write_bytes(write, user, numbering->prefix, numbering->prefix_length))
        {
            return false;
        }
        quantity(record, page->paper->width);
        quantity(record + 24, page->paper->height);
        /* A page written in a paginate's text: 1 + that paginate, and whether it paints the
         * paginate's decorations for want of its own. */
        encode(record + 48, 8, page->inserted);
        encode(record + 56, 8, page->decorated != SIZE_MAX);
        /* With a binding: 1 left, 2 right; bits 8 and 9 what a break made of it:
         * opened by a `break-before` page break, or a blank page a side break or a spread
         * inserted. */
        /* Its side, what a break made of it, and (bits 16 and 17) whether it is a page of a
         * spread and the first one (LANGUAGE §7). */
        /* Bits 24 to 27 and 28 to 31 the header and the footer it shows
         * (litryn_publishing_margin_shown). */
        encode(record + 64, 8,
               (litryn_u64)page->side | (litryn_u64)page->opening << 8 |
                   (page->in_spread ? 1u << 16 : 0u) |
                   (page->in_spread && page->spread.length ? 1u << 17 : 0u) |
                   (litryn_u64)litryn_publishing_margin_shown(view, i, 0) << 24 |
                   (litryn_u64)litryn_publishing_margin_shown(view, i, 1) << 28);
        quantity(record + 72, page->paper->bleed[0]);
        encode(record + 96, 8, page->sequence == SIZE_MAX ? UINT64_MAX : page->sequence);
        encode(record + 104, 8, page_place.occurrence);
        /* Its numbering's style (plus 8 for a format) and start (zero for none). */
        encode(record + 112, 8, numbering->style + (numbering->format ? 8u : 0u));
        encode(record + 120, 8, numbering->start);
        /* Its other bleed edges, right, bottom, left, and its slug, top to left (LANGUAGE §7,
         * each edge from the trim). */
        for (size_t k = 1; k < 4; ++k)
        {
            quantity(record + 128 + (k - 1) * 24, page->paper->bleed[k]);
        }
        for (size_t k = 0; k < 4; ++k)
        {
            quantity(record + 200 + k * 24, page->paper->slug[k]);
        }
        /* Its margins, top to left, each from the trim on its side (LANGUAGE §7). */
        for (size_t k = 0; k < 4; ++k)
        {
            quantity(record + 296 + k * 24, page->paper->margins[k]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_PAGE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->single_story_count; ++i)
    {
        const litryn_publishing_story *story = &view->stories[i];
        if (!write_name(write, user, story->id))
        {
            return false;
        }
        encode(record, 8, story->first_frame == SIZE_MAX ? UINT64_MAX : story->first_frame);
        /* Its text's starting style, its owner's `text-style:` (§6). */
        size_t style = SIZE_MAX;
        for (size_t k = 0; story->text_style[0] && k < view->style_count; ++k)
        {
            if (!strcmp(view->styles[k].id, story->text_style))
            {
                style = k;
            }
        }
        encode(record + 8, 8, style == SIZE_MAX ? UINT64_MAX : style);
        encode(record + 16, 8, story->sequence == SIZE_MAX ? UINT64_MAX : story->sequence);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_STORY))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->source_frame_count + generated; ++i)
    {
        const litryn_publishing_frame_view frame_position =
            litryn_publishing_frame_at(view->order, i);
        const litryn_publishing_frame *frame = frame_position.definition;
        if (!write_name(write, user, frame_position.id))
        {
            return false;
        }
        encode(record, 8, frame_position.page);
        encode(record + 8, 8, frame->story);
        encode(record + 16, 8, frame_position.next == SIZE_MAX ? UINT64_MAX : frame_position.next);
        encode(record + 24, 8, frame->columns);
        encode(record + 32, 8, frame_position.paint);
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            quantity(record + 40 + j * 24, frame->lengths[j]);
        }
        encode(record + 184, 8, frame->generated);
        encode(record + 192, 8, frame->sequence == SIZE_MAX ? UINT64_MAX : frame->sequence);
        encode(record + 200, 8, frame_position.occurrence);
        encode(record + 208, 8, frame->node == SIZE_MAX ? UINT64_MAX : frame->node);
        /* Bit 0 its column balance; bits 8 to 15 its shape (0 none, 1 an ellipse call, 2 a
         * rectangle call, 3 a declared outline, 4 another call; text on a path: 5 along a
         * declared outline, 6 along another call) and, for a declared one, bits 16 to 47 its
         * place among the declared outlines; bit 48 a path read backwards (path-side: bottom),
         * bits 49 and 50 its path-align and 51 to 53 its path-effect
         * (litryn_publishing_path_align, _effect); bits 54 and 55 its vertical-align and 56 to
         * 58 its first-baseline (litryn_publishing_vertical_align, _first_baseline);
         * bits 59 and 60 its `grow` (litryn_publishing_grow, 0 for a frame with its
         * height written), whose height (and with up its y) here are derived from its text. */
        litryn_u64 shape = 0;
        litryn_u64 named = 0;
        if (frame->shaped && frame->shape < view->shape_count)
        {
            const litryn_publishing_shape *outline = &view->shapes[frame->shape];
            shape = frame->along && frame->shape_id[0]                   ? 5u
                    : frame->along                                       ? 6u
                    : frame->shape_id[0]                                 ? 3u
                    : outline->kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE   ? 1u
                    : outline->kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE ? 2u
                                                                         : 4u;
            for (size_t k = 0; (shape == 3u || shape == 5u) && k < frame->shape; ++k)
            {
                named += view->shapes[k].id[0] != 0;
            }
        }
        encode(record + 216, 8,
               (litryn_u64)frame->column_balance | (litryn_u64)frame->wrap_ignore << 1 |
                   shape << 8 | named << 16 | (litryn_u64)frame->path_bottom << 48 |
                   (litryn_u64)frame->path_align << 49 | (litryn_u64)frame->path_effect << 51 |
                   (litryn_u64)frame->vertical_align << 54 |
                   (litryn_u64)frame->first_baseline << 56 | (litryn_u64)frame->grow << 59);
        /* A shaped frame's or a path frame's bounds from its origin (left, top), Q31.32: its box
         * stands there, not at x and y. */
        encode(record + 224, 8, frame->shaped ? (litryn_u64)frame->shape_box[0] : 0);
        encode(record + 232, 8, frame->shaped ? (litryn_u64)frame->shape_box[1] : 0);
        /* Its first-baseline length, zero for a word. */
        quantity(record + 240,
                 frame->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH
                     ? frame->first_baseline_length
                     : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FRAME))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->sequence_count; ++i)
    {
        const litryn_publishing_sequence *t = &view->sequences[i];
        if (!write_name(write, user, t->id))
        {
            return false;
        }
        for (size_t j = 0; j < LITRYN_PUBLISHING_SEQUENCE_LENGTHS; ++j)
        {
            quantity(record + j * 24, t->lengths[j]);
        }
        const litryn_u64 tail[] = {t->columns,
                                   t->story == SIZE_MAX ? UINT64_MAX : t->story,
                                   t->minimum,
                                   t->occurrences,
                                   t->first_page == SIZE_MAX ? UINT64_MAX : t->first_page,
                                   t->column_balance};
        for (size_t j = 0; j < sizeof(tail) / sizeof(*tail); ++j)
        {
            encode(record + 168 + j * 8, 8, tail[j]);
        }
        /* Its generated pages' bleed, top to left, as on a right page. */
        for (size_t k = 0; k < 4; ++k)
        {
            quantity(record + 216 + k * 24, t->bleed[k]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_FLOW))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->style_count; ++i)
    {
        /* Its names, its id and its `for:` selector's kind ("" none), then its words. */
        if (!write_name(write, user, view->styles[i].id) ||
            !write_name(write, user, view->styles[i].for_kind))
        {
            return false;
        }
        encode(record, 8, view->styles[i].base == SIZE_MAX ? UINT64_MAX : view->styles[i].base);
        const litryn_publishing_paragraph *paragraph = &view->styles[i].paragraph;
        encode(record + 8, 8, paragraph->specified);
        for (size_t field = 0; field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS; ++field)
        {
            const litryn_quantity_length value =
                (paragraph->specified & (1u << field))
                    ? paragraph->lengths[field]
                    : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            if (value.em.numerator)
            {
                /* A relative leading (LANGUAGE §6): 0/1 with sign word 2, written in Source. */
                quantity(record + 16 + field * 24,
                         (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
                encode(record + 16 + field * 24 + 16, 8, 2);
            }
            else
            {
                quantity(record + 16 + field * 24, value);
            }
        }
        encode(record + 88, 8, paragraph->break_before);
        encode(record + 96, 8, paragraph->keep_with_next);
        encode(record + 104, 8, paragraph->orphans);
        encode(record + 112, 8, paragraph->widows);
        /* Its `for:` selector's command (empty without one) and level (0 none). */
        memset(record + 120, 0, 16);
        memcpy(record + 120, view->styles[i].for_command, strlen(view->styles[i].for_command));
        encode(record + 136, 8, view->styles[i].for_level);
        /* Its paragraph box (LANGUAGE §6): bit k when it sets property k, fill, stroke,
         * corner, inset and box-width. */
        encode(record + 144, 8, view->styles[i].box_specified);
        style_values(record + 152, &view->styles[i]);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_STYLE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->furniture_count; ++i)
    {
        if (!write_name(write, user, view->furniture[i].id))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->copy_count; ++i)
    {
        const litryn_publishing_copy copy = litryn_publishing_copy_at(view->order, i);
        encode(record, 8, copy.page);
        encode(record + 8, 8, copy.text->item);
        for (size_t field = 0; field < 4; ++field)
        {
            quantity(record + 16 + 24 * field, copy.text->resolved.lengths[field]);
        }
        encode(record + 112, 8, litryn_publishing_frame_at(view->order, copy.frame).paint);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_INSTANCE))
        {
            return false;
        }
    }
    /* An artwork's rows have no page; its uses paint them. Layer rows use the index each object
     * has on the wire. */
    for (size_t i = 0; i < view->graphic_count; ++i)
    {
        const litryn_publishing_graphic *g = view->graphics + i;
        if (g->page == SIZE_MAX)
        {
            continue;
        }
        memset(record, 0, sizeof(record));
        if (!write_name(write, user, g->id))
        {
            return false;
        }
        encode(record, 8, g->page);
        encode(record + 8, 8, g->kind);
        /* x and y, then a box's width and height or a line's run, its `to:`, then a line's
         * stroke width. */
        const bool line = g->kind == LITRYN_PUBLISHING_LINE;
        for (size_t j = 0; j < 5; ++j)
        {
            litryn_quantity_length q = g->lengths[j];
            if (j == 4 && !line)
            {
                q = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            }
            quantity(record + 16 + 24 * j, q);
        }
        for (size_t j = 0; j < 3; ++j)
        {
            encode(record + 136 + 8 * j, 8, g->rgb[j]);
        }
        encode(record + 160, 8, g->paint);
        encode(record + 168, 8, g->node);
        /* Its extent is its outline's, derived: a path's segments or a drawn outline's. */
        encode(record + 176, 8, g->shape != SIZE_MAX || g->kind == LITRYN_PUBLISHING_PATH);
        /* Which outline it draws: 1 a declared one, named among its names; 2, 3 and 4 a union, an
         * intersection or a subtraction written where it is drawn; 0 none. */
        if (g->shape != SIZE_MAX)
        {
            const litryn_publishing_shape *outline = view->shapes + g->shape;
            encode(record + 184, 8,
                   outline->id[0] ? 1u
                   : outline->kind != LITRYN_PUBLISHING_SHAPE_COMBINE
                       ? 0u
                       : 2u + (unsigned)outline->combine);
            if (!write_name(write, user, outline->id))
            {
                return false;
            }
        }
        else if (!write_name(write, user, ""))
        {
            return false;
        }
        /* Its stroke (LANGUAGE §5): whether it paints one; how it is written (0 not, 1 a
         * paint, 2 a record, 3 a line's name, 4 by edge); its width, for every shape; then cap,
         * join, align, start and end, a byte each from the low one, and the dash pattern (0 solid,
         * 1 the editor's dashed [3pt, 2pt], 2 its dotted [1pt, 1pt], 3 any other). */
        const litryn_publishing_line_part *stroke = litryn_publishing_graphic_parts(view, g).line;
        const litryn_line_value *l = &stroke->line;
        bool parts = false;
        for (size_t k = 0; k < LITRYN_LINE_PARTS; ++k)
        {
            parts |= stroke->bindings[k].length != 0;
        }
        encode(record + 192, 8, (g->paints & LITRYN_PUBLISHING_STROKED) != 0);
        encode(record + 200, 8,
               g->edges                 ? 4u
               : stroke->named          ? 3u
               : parts                  ? 2u
               : g->stroke_value.length ? 1u
                                        : 0u);
        quantity(record + 208, g->lengths[4]);
        /* A dash in points, exactly: its length times 72 is that many inches. */
        const litryn_quantity_length *d = NULL;
        size_t n = 0;
        const bool pair = litryn_stop_table_dash(view->stops, l->dash, &d, &n) && n == 2 &&
                          !d[0].em.numerator && !d[1].em.numerator &&
                          d[0].absolute.numerator <= 72 && d[1].absolute.numerator <= 72 &&
                          d[0].absolute.denominator <= 72 && d[1].absolute.denominator <= 72;
        const litryn_u64 on = pair ? d[0].absolute.numerator * 72 : 0;
        const litryn_u64 off = pair ? d[1].absolute.numerator * 72 : 0;
        const litryn_u64 on_at = pair ? d[0].absolute.denominator : 0;
        const litryn_u64 off_at = pair ? d[1].absolute.denominator : 0;
        const unsigned dash = !l->dash_count                                 ? 0u
                              : pair && on == 3 * on_at && off == 2 * off_at ? 1u
                              : pair && on == on_at && off == off_at         ? 2u
                                                                             : 3u;
        encode(record + 232, 8,
               (litryn_u64)l->cap | (litryn_u64)l->join << 8 | (litryn_u64)l->align << 16 |
                   (litryn_u64)l->start << 24 | (litryn_u64)l->end << 32 | (litryn_u64)dash << 40);
        /* Print colour (LANGUAGE §5): its overprint (bit 0 fill, bit 1 stroke) and its fill's
         * ink space (its stroke's for a line), then that ink's four channels, a share in
         * hundredths of a percent each for CMYK. */
        encode(record + 240, 8, (litryn_u64)g->overprint | (litryn_u64)g->ink.space << 8);
        encode(record + 248, 8,
               (litryn_u64)g->ink.value[0] << 48 | (litryn_u64)g->ink.value[1] << 32 |
                   (litryn_u64)g->ink.value[2] << 16 | g->ink.value[3]);
        /* Its paints as its fields show them: at 256 the one `rgb` holds, a fill's or a line's
         * stroke's, at 264 any other shape's stroke's, each as a frame's below (0 none, 1
         * painted but not by a name, 2 the built-in black, the default line's too); at 272 that
         * stroke's colour in bits 0 to 23, then whether the shape itself writes the paint at 256
         * (bit 24), the stroke's (25) and its width (26), the rest being what it comes to. */
        const bool styled_stroke = (g->styled_options & LITRYN_PUBLISHING_STYLED_STROKE) != 0;
        const bool stroke_written = !g->edges && (stroke->named || stroke->parts[0].length ||
                                                  (!parts && g->stroke_value.length));
        const size_t stroke_paint = !(g->paints & LITRYN_PUBLISHING_STROKED) ? 0u
                                    : g->edges                               ? 1u
                                    : !stroke_written && !styled_stroke      ? 2u
                                                                             : g->stroke_name + 1;
        const bool outlined = !line && stroke_paint && !g->edges;
        encode(record + 256, 8,
               line                                      ? stroke_paint
               : !(g->paints & LITRYN_PUBLISHING_FILLED) ? 0u
                                                         : g->fill_name + 1);
        encode(record + 264, 8, line ? 0u : stroke_paint);
        encode(record + 272, 8,
               (outlined
                    ? (litryn_u64)g->stroke_rgb[0] << 16 | g->stroke_rgb[1] << 8 | g->stroke_rgb[2]
                    : 0u) |
                   (litryn_u64)(line ? stroke_written : g->color_value.length != 0) << 24 |
                   (litryn_u64)(!line && stroke_written) << 25 |
                   (litryn_u64)(stroke->named || g->origins[4].length) << 26);
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_GRAPHIC))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->image_count; ++i)
    {
        const litryn_publishing_image *image = view->images + i;
        if (image->page == SIZE_MAX)
        {
            continue;
        }
        memset(record, 0, sizeof(record));
        if (!write_name(write, user, image->id))
        {
            return false;
        }
        encode(record, 8, image->page);
        memcpy(record + 8, image->digest, 32);
        for (size_t j = 0; j < 4; ++j)
        {
            const bool written = j < 2 || (image->specified & (j == 2 ? 1u : 2u));
            if (written)
            {
                quantity(record + 40 + 24 * j, image->lengths[j]);
            }
        }
        /* Where the image tools act (litryn_publishing_image_frame), exactly. */
        litryn_publishing_image_frame frame = {.parent = SIZE_MAX, .group = SIZE_MAX};
        if (litryn_publishing_image_frame_get(graph->result, i, &frame) != LITRYN_OK)
        {
            /* A copy a flow repeats: no tool acts on it. */
            for (size_t j = 0; j < 4; ++j)
            {
                frame.window[j] = frame.placed[j] =
                    (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            }
        }
        encode(record + 136, 8, frame.group == SIZE_MAX ? UINT64_MAX : frame.group);
        /* Bit 8 distinguishes unavailable resolution from a real reading of
         * zero ppi. The two unsigned axes follow the placed rectangle. */
        uint32_t ppi[2];
        const bool measured = litryn_live_image_resolution(view, i, ppi);
        /* Bit 9 introduces a trailing length-prefixed alt string. Zero bytes
         * explicitly mark decoration, distinct from no authored option. */
        const bool alt = image->alt_binding.length != 0;
        encode(record + 144, 8, image->specified | (measured ? 256u : 0u) | (alt ? 512u : 0u));
        if (measured)
        {
            encode(record + 368, 4, ppi[0]);
            encode(record + 372, 4, ppi[1]);
        }
        encode(record + 152, 8, frame.parent == SIZE_MAX ? UINT64_MAX : frame.parent);
        encode(record + 160, 8, image->paint);
        encode(record + 168, 8, image->node);
        for (size_t j = 0; j < 4; ++j)
        {
            quantity(record + 176 + 24 * j, frame.window[j]);
            quantity(record + 272 + 24 * j, frame.placed[j]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_IMAGE) ||
            (alt && !write_name(write, user, view->strings + image->alt)))
        {
            return false;
        }
    }
    size_t unnamed_artworks = 0;
    size_t instances = 0;
    for (size_t i = 0; i < view->owner_count; ++i)
    {
        const litryn_publishing_owner *owner = view->owners + i;
        if (owner->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && (!owner->id[0] || owner->instance))
        {
            /* An artwork no declaration names (a one-off mask, a shape in text), `@artworkN`, or
             * an instance of a declared one drawn with a use's inputs (LANGUAGE §12 "Inputs"),
             * `@instanceN`: names no source can spell. */
            const char *const stem = owner->instance ? "@instance" : "@artwork";
            char unnamed[64] = {0};
            const size_t at = strlen(stem);
            memcpy(unnamed, stem, at);
            char digits[24];
            size_t count = 0;
            for (size_t n = owner->instance ? ++instances : ++unnamed_artworks; n; n /= 10)
            {
                digits[count++] = (char)('0' + n % 10);
            }
            for (size_t k = 0; k < count; ++k)
            {
                unnamed[at + k] = digits[count - 1 - k];
            }
            if (!write_name(write, user, unnamed))
            {
                return false;
            }
        }
        else
        {
            if (!write_name(write, user, owner->id))
            {
                return false;
            }
        }
        const litryn_u64 words[] = {owner->kind,
                                    owner->sequence == SIZE_MAX ? UINT64_MAX : owner->sequence,
                                    owner->first,
                                    owner->end,
                                    own_start(owner->declaration),
                                    own_length(owner->declaration)};
        for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
        {
            encode(record + j * 8, 8, words[j]);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_OWNER))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->node_count; ++i)
    {
        const litryn_publishing_node *node = view->nodes + i;
        memset(record, 0, sizeof(record));
        /* What Layers says about it, and the map editing geometry needs. Nothing here grants an
         * edit: planners decide from the source. */
        const litryn_publishing_effect *e = litryn_publishing_node_effect(view, node);
        /* Its names: its id, its clip's and its mask's, on a top-level row, when the document
         * declares layers, its document layer's (empty otherwise), and its text wrap's gap
         * (litryn_publishing_wrap_gap_text); then its words. */
        char gap[1024];
        if (litryn_publishing_wrap_gap_text(graph->result, i, gap, sizeof(gap)) != LITRYN_OK)
        {
            return false;
        }
        const char *layer_name =
            view->document_layer_count && !node->depth
                ? view->document_layers[node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT
                                            ? view->default_layer
                                            : node->layer]
                : "";
        if (!write_name(write, user, node->id) || !write_name(write, user, e->clip_id) ||
            !write_name(write, user, e->mask_id) || !write_name(write, user, layer_name) ||
            !write_name(write, user, gap))
        {
            return false;
        }
        const litryn_u64 words[] = {node->kind,
                                    node->owner,
                                    node->parent == SIZE_MAX ? UINT64_MAX : node->parent,
                                    node->end,
                                    node->depth,
                                    node->leaves,
                                    own_start(node->declaration),
                                    own_length(node->declaration)};
        for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
        {
            encode(record + j * 8, 8, words[j]);
        }
        const unsigned flags =
            (e->has_translate ? 1u : 0u) | (e->has_rotate ? 2u : 0u) | (e->has_scale ? 4u : 0u) |
            (e->clip != SIZE_MAX ? 8u : 0u) | (e->mask != SIZE_MAX ? 16u : 0u) |
            (e->has_opacity ? 32u : 0u) | (e->has_matrix ? 64u : 0u) |
            /* A use of an artwork rather than a decoration. */
            (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE && view->placements[node->object].use
                 ? 128u
                 : 0u) |
            /* Bits 8 to 12: its blend mode, zero for normal. */
            (e->blend & 31u) << 8 |
            /* Bits 13 and 14: a shadow, a glow (LANGUAGE §5). */
            (e->shade[LITRYN_PUBLISHING_SHADOW].present ? 1u << 13 : 0u) |
            (e->shade[LITRYN_PUBLISHING_GLOW].present ? 1u << 14 : 0u) |
            /* Bit 15: a feather, its length at 776 (numerator, denominator; positive). */
            (e->has_feather ? 1u << 15 : 0u);
        /* Above the flags, the object's own named style row plus one. The rows
         * themselves fit in the bounded response, well below 48 bits. */
        const litryn_u64 style = node->own_style;
        if (style > (UINT64_MAX >> 16))
        {
            return false;
        }
        encode(record + 64, 8, flags | (style << 16));
        /* On a non-printing document layer, its own or its parent's: shown here, never output
         * (LANGUAGE §12). */
        const size_t layer =
            node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? view->default_layer : node->layer;
        encode(record + 72, 8,
               view->document_layer_count && view->non_printing_layers[layer] ? 1u : 0u);
        const int64_t world[] = {node->world.a, node->world.b, node->world.c,
                                 node->world.d, node->world.e, node->world.f};
        for (size_t j = 0; j < 6; ++j)
        {
            encode(record + 80 + j * 8, 8, (litryn_u64)world[j]);
        }
        /* A group's authored values, for its inspector. Absent ones are zero. */
        if (e->has_translate)
        {
            quantity(record + 128, e->translate[0]);
            quantity(record + 152, e->translate[1]);
        }
        if (e->has_origin)
        {
            quantity(record + 176, e->origin[0]);
            quantity(record + 200, e->origin[1]);
        }
        /* The inspector shows the source's turn, counter-clockwise; the row keeps clockwise. */
        litryn_quantity_rational rotation = e->rotate;
        rotation.negative = !rotation.negative && rotation.numerator != 0;
        const litryn_quantity_rational *ratios[] = {
            e->has_rotate ? &rotation : NULL, e->has_scale ? &e->scale[0] : NULL,
            e->has_scale ? &e->scale[1] : NULL, e->has_opacity ? &e->opacity : NULL};
        for (size_t j = 0; j < 4; ++j)
        {
            if (ratios[j])
            {
                rational(record + 224 + j * 24, *ratios[j]);
            }
        }
        if (e->clip != SIZE_MAX && !e->clip_id[0] && !e->clip_bounds &&
            view->shapes[e->clip].kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE &&
            !view->shapes[e->clip].corner.form)
        {
            for (size_t j = 0; j < 4; ++j)
            {
                quantity(record + 320 + 24 * j, view->shapes[e->clip].lengths[j]);
            }
        }
        /* The artwork an instance places, as an owner row: the declared one, whose inputs the
         * use gives, whichever instance of it the use draws. */
        encode(record + 416, 8,
               node->kind == LITRYN_PUBLISHING_NODE_INSTANCE
                   ? declared_artwork(view, view->placements[node->object].artwork)
                   : UINT64_MAX);
        /* The pages it is on: a decoration's `first`/`rest` key, else every one. */
        encode(record + 424, 8,
               node->on == LITRYN_PUBLISHING_PAGES_ALL     ? 0u
               : node->on == LITRYN_PUBLISHING_PAGES_FIRST ? 1u
               : node->on == LITRYN_PUBLISHING_PAGES_REST  ? 2u
                                                           : 3u); /* By side. */
        /* Page from its children's coordinates: world, then a group's fit. */
        const int64_t content[] = {node->content.a, node->content.b, node->content.c,
                                   node->content.d, node->content.e, node->content.f};
        for (size_t j = 0; j < 6; ++j)
        {
            encode(record + 432 + j * 8, 8, (litryn_u64)content[j]);
        }
        /* A group's box, its fit, content-align and whether it clips to the box; a sized use's
         * box, its artwork scaled in proportion (LANGUAGE §5 "Placed pictures size alike"). */
        const litryn_publishing_placement *sized = node->kind == LITRYN_PUBLISHING_NODE_INSTANCE &&
                                                           node->object < view->placement_count &&
                                                           view->placements[node->object].scaled
                                                       ? view->placements + node->object
                                                       : NULL;
        if (e->has_box || sized)
        {
            quantity(record + 480, sized ? sized->size[0] : e->box[0]);
            quantity(record + 504, sized ? sized->size[1] : e->box[1]);
        }
        encode(record + 528, 8, e->fit);
        encode(record + 536, 8,
               e->fit != LITRYN_PUBLISHING_FIT_NONE || e->arrange ? e->content_align : 4u);
        /* 1 `clip: bounds`, 2 `clip: outline`. */
        encode(record + 544, 8, e->clip_bounds ? 1u : e->clip_outline ? 2u : 0u);
        /* A group's shadow, then its glow, 112 bytes each from 552 (a group has no box paint):
         * its paint as 0xRRGGBB, offset x and y, blur, and opacity as a Ratio, as the graph
         * merged them over the defaults; all zero where it has none. */
        for (unsigned which = 0;
             node->kind == LITRYN_PUBLISHING_NODE_GROUP && which < LITRYN_PUBLISHING_SHADES;
             ++which)
        {
            const litryn_publishing_shade *shade = &e->shade[which];
            if (!shade->present)
            {
                continue;
            }
            unsigned char *at = record + 552 + (size_t)112 * which;
            encode(at, 8, (litryn_u64)shade->rgb[0] << 16 | shade->rgb[1] << 8 | shade->rgb[2]);
            quantity(at + 8, shade->offset[0]);
            quantity(at + 32, shade->offset[1]);
            quantity(at + 56, shade->blur);
            encode(at + 80, 8, shade->opacity.numerator);
            encode(at + 88, 8, shade->opacity.denominator);
            encode(at + 96, 8, shade->opacity.negative);
        }
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP && e->has_feather)
        {
            encode(record + 776, 8, e->feather.absolute.numerator);
            encode(record + 784, 8, e->feather.absolute.denominator);
        }
        /* Its text wrap: bit 0 whether text can follow its outline
         * (litryn_publishing_outline_followed), its kind in bits 16 to 23, its side in bits 24 to
         * 31. */
        const litryn_publishing_wrap *wrap = litryn_publishing_node_wrap(view, node);
        encode(record + 792, 8,
               (litryn_u64)litryn_publishing_outline_followed(graph->result, i) |
                   (litryn_u64)wrap->kind << 16 | (litryn_u64)wrap->side << 24);
        /* A frame's own paint and a frame's or rectangle's corner (LANGUAGE §5), for their
         * inspectors: each paint 0 none, 1 written but not as a name, 2 to 12 black, white,
         * paper, registration, red, green, blue, cyan, magenta, yellow and gray, 13 + k shared
         * value k; the stroke's form (0 not written, 1 a
         * paint, 2 a record, 3 a line's name, 4 by edge) and width; the corner's form (0 not
         * written, 1 one length, 2 a record) and that length. */
        const litryn_publishing_graphic *box = NULL;
        bool frame = false;
        if (node->kind == LITRYN_PUBLISHING_NODE_FRAME && node->object < view->frame_count &&
            litryn_publishing_frame_at(view->order, node->object).definition->paint_box)
        {
            box = view->frame_paints +
                  litryn_publishing_frame_at(view->order, node->object).definition->paint_box - 1;
            frame = true;
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
                 node->object < view->graphic_count &&
                 view->graphics[node->object].kind == LITRYN_PUBLISHING_RECTANGLE &&
                 view->graphics[node->object].shape == SIZE_MAX)
        {
            box = view->graphics + node->object;
        }
        const litryn_publishing_part_view box_parts =
            box ? litryn_publishing_graphic_parts(view, box) : (litryn_publishing_part_view){0};
        if (box && frame)
        {
            bool parts = false;
            for (size_t k = 0; k < LITRYN_LINE_PARTS; ++k)
            {
                parts |= box_parts.line->bindings[k].length != 0;
            }
            encode(record + 552, 8,
                   !(box->paints & LITRYN_PUBLISHING_FILLED) ? 0u : box->fill_name + 1);
            encode(record + 560, 8,
                   !(box->paints & LITRYN_PUBLISHING_STROKED) ? 0u : box->stroke_name + 1);
            encode(record + 568, 8,
                   box->edges                 ? 4u
                   : box_parts.line->named    ? 3u
                   : parts                    ? 2u
                   : box->stroke_value.length ? 1u
                                              : 0u);
            quantity(record + 576, box->lengths[4]);
        }
        if (box)
        {
            /* Its corners: top-left at 608, then top-right, bottom-right and
             * bottom-left from 832, 24 bytes each, when a corner is written; at 904, each part
             * it takes from its object style (LITRYN_PUBLISHING_STYLED_PART_*): bit 0 its fill,
             * 1 and 2 its stroke's paint and width, 3 + k and 7 + k edge k's paint and width,
             * 11 + k corner k's radius. */
            const litryn_publishing_corner *corner = &box_parts.corner->corner;
            encode(record + 600, 8, corner->form);
            if (corner->form)
            {
                quantity(record + 608, corner->radius[0]);
                for (size_t k = 1; k < 4; ++k)
                {
                    quantity(record + 832 + 24 * (k - 1), corner->radius[k]);
                }
            }
            encode(record + 904, 8, box->styled_parts);
        }
        if (box && box->edges && box->edges <= view->box_edge_count)
        {
            /* Its stroke by edge (LANGUAGE §12), top, right, bottom, left, 40 bytes each: how
             * the edge is written (0 not, 1 a paint, 2 a record, 3 a line's name), its paint as
             * above, and its width when it paints. */
            const litryn_publishing_stroke_edges *row = view->box_edges + box->edges - 1;
            for (size_t k = 0; k < 4; ++k)
            {
                const litryn_publishing_stroke_edge *edge = &row->edge[k];
                if (!(row->written >> k & 1u))
                {
                    continue;
                }
                bool parted = false;
                for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
                {
                    parted |= edge->bindings[part].length != 0;
                }
                unsigned char *at = record + 632 + 40 * k;
                encode(at, 8, edge->named ? 3u : parted ? 2u : 1u);
                encode(at + 8, 8, edge->line.painted ? edge->paint_name + 1 : 0u);
                if (edge->line.painted)
                {
                    quantity(at + 16, edge->line.width);
                }
            }
        }
        /* A group carries no box corners. At 832 and 856 it has its two skew angles
         * in source degrees, or zero bytes when no skew is written. */
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP && e->has_skew)
        {
            rational(record + 832, e->skew[0]);
            rational(record + 856, e->skew[1]);
        }
        /* How a group arranges its children (LANGUAGE §5): at 800 its kind in
         * bits 0 and 1 (none, row, column, grid), bit 2 a grid counted by rows, bit 3 set on a
         * node an arrangement moves, a grid's count from bit 16; its gap at 808 when it
         * arranges. */
        encode(record + 800, 8,
               (litryn_u64)(e->arrange & 3u) | (e->arrange_rows ? 4u : 0u) |
                   (e->arranged ? 8u : 0u) | (litryn_u64)e->arrange_count << 16);
        if (e->arrange)
        {
            quantity(record + 808, e->gap);
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_NODE))
        {
            return false;
        }
    }
    for (size_t page = 0; page < view->page_count; ++page)
    {
        const litryn_publishing_page_view sheet = litryn_publishing_page_at(view->order, page);
        for (size_t i = 0; i < sheet.layer_count; ++i)
        {
            const litryn_publishing_layer local = litryn_publishing_layer_bind(
                view->sequences, &sheet, view->layer_rows[sheet.first_layer + i]);
            const litryn_publishing_layer *layer = &local;
            const size_t object = layer->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC
                                      ? object_row(view, true, layer->object)
                                  : layer->kind == LITRYN_PUBLISHING_LAYER_IMAGE
                                      ? object_row(view, false, layer->object)
                                      : layer->object;
            const litryn_u64 words[] = {
                page, layer->owner, layer->node == SIZE_MAX ? UINT64_MAX : layer->node,
                object == SIZE_MAX || layer->kind == LITRYN_PUBLISHING_LAYER_INSTANCE ? UINT64_MAX
                                                                                      : object,
                /* Bits 8 up: one more than the document layer of an artwork's part, zero for all.
                 */
                (litryn_u64)layer->kind | (layer->part == LITRYN_PUBLISHING_LAYER_DEFAULT
                                               ? 0u
                                               : (litryn_u64)(layer->part + 1) << 8),
                layer->depth, layer->paint,
                /* The paint's own source index, as the page writes it. */
                layer->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC ? layer->object
                : layer->kind == LITRYN_PUBLISHING_LAYER_IMAGE ? view->graphic_count + layer->object
                                                               : UINT64_MAX};
            for (size_t j = 0; j < sizeof(words) / sizeof(*words); ++j)
            {
                encode(record + j * 8, 8, words[j]);
            }
            if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_LAYER))
            {
                return false;
            }
        }
    }
    for (size_t i = 0; i < view->shape_count; ++i)
    {
        if (view->shapes[i].id[0])
        {
            if (!write_name(write, user, view->shapes[i].id))
            {
                return false;
            }
        }
    }
    /* Declared faces: a family's name and which face. */
    for (size_t i = 0; i < view->font_count; ++i)
    {
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_FONT);
        encode(record, 8, (view->fonts[i].weight == 700) + 2u * view->fonts[i].italic);
        if (!write_bytes(write, user, view->fonts[i].family, view->fonts[i].family_length) ||
            !write(user, record, LITRYN_APP_RECORD_PUBLISHING_FONT))
        {
            return false;
        }
    }
    /* Shared values with their readers, and each relationship a field holds. */
    for (size_t i = 0; i < view->value_count; ++i)
    {
        const litryn_publishing_value *v = view->values + i;
        size_t readers = 0;
        for (size_t u = 0; u < view->value_use_count; ++u)
        {
            readers += view->value_uses[u].value == i;
        }
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_VALUE);
        if (!write_name(write, user, v->id) || !write_value(write, user, view->stops, v))
        {
            return false;
        }
        encode(record, 8, own_start(v->spelled));
        encode(record + 8, 8, own_length(v->spelled));
        encode(record + 16, 8, readers);
        memcpy(record + 24, v->text, strlen(v->text));
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_VALUE))
        {
            return false;
        }
    }
    for (size_t i = 0; i < view->value_binding_count; ++i)
    {
        const litryn_publishing_value_binding *b = view->value_bindings + i;
        /* Its name, the object holding the field (empty for none), then its words. */
        if (!write_name(write, user, b->owner))
        {
            return false;
        }
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_BINDING);
        memcpy(record, b->field, strlen(b->field));
        encode(record + 32, 8, own_start(b->origin));
        encode(record + 40, 8, own_length(b->origin));
        /* A field reading only calls has no first value: all ones on every word size. */
        encode(record + 48, 8, b->first_value == SIZE_MAX ? UINT64_MAX : b->first_value);
        (void)litryn_publishing_value_spell(&b->value, (char *)record + 56, 64);
        record[119] = 0;
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_BINDING))
        {
            return false;
        }
    }
    /* A ready graph ends with the document's identity, its CMYK profile's path (LANGUAGE §5)
     * and its hyphenation exceptions (§6): six lengths, then each value's bytes, each padded to
     * eight bytes; then its
     * layers: their count and the non-printing ones' bits, then each name, bottom first. A
     * refused graph is its header alone. */
    if (graph->outcome != LITRYN_PUBLISHING_READY)
    {
        return true;
    }
    const char *fields[IDENTITY_FIELDS];
    size_t field_length[IDENTITY_FIELDS];
    identity_fields(view, fields, field_length);
    memset(record, 0, (size_t)8 * IDENTITY_FIELDS);
    for (size_t i = 0; i < IDENTITY_FIELDS; ++i)
    {
        encode(record + i * 8, 8, field_length[i]);
    }
    if (!write(user, record, (size_t)8 * IDENTITY_FIELDS))
    {
        return false;
    }
    for (size_t i = 0; i < IDENTITY_FIELDS; ++i)
    {
        static const unsigned char zero[8] = {0};
        const size_t pad = (8 - field_length[i] % 8) % 8;
        if ((field_length[i] && !write(user, (const unsigned char *)fields[i], field_length[i])) ||
            (pad && !write(user, zero, pad)))
        {
            return false;
        }
    }
    /* Its document layers, bottom first: their count, then each one's name and its word, 1 when
     * it is non-printing. */
    encode(record, 8, view->document_layer_count);
    if (!write(user, record, 8))
    {
        return false;
    }
    for (size_t i = 0; i < view->document_layer_count; ++i)
    {
        encode(record, 8, view->non_printing_layers[i] ? 1u : 0u);
        if (!write_name(write, user, view->document_layers[i]) || !write(user, record, 8))
        {
            return false;
        }
    }
    /* The baseline grid (LANGUAGE §4): its increment and start in inches, each a numerator and
     * a denominator (zero increment: none). */
    const litryn_quantity_length grid[2] = {view->baseline_grid, view->baseline_grid_start};
    for (size_t i = 0; i < 2; ++i)
    {
        const bool set = grid[i].absolute.numerator != 0;
        encode(record + 16 * i, 8, set ? grid[i].absolute.numerator : 0);
        encode(record + 16 * i + 8, 8, set ? grid[i].absolute.denominator : 1);
    }
    if (!write(user, record, 32))
    {
        return false;
    }
    /* The size a paginate or page writing none takes, its width and height in inches, each a
     * numerator and a denominator. */
    const litryn_quantity_length size[2] = {view->page_width, view->page_height};
    for (size_t i = 0; i < 2; ++i)
    {
        encode(record + 16 * i, 8, size[i].absolute.numerator);
        encode(record + 16 * i + 8, 8, size[i].absolute.denominator);
    }
    if (!write(user, record, 32))
    {
        return false;
    }
    /* The paper's colour (LANGUAGE §5): its name when it is one (empty
     * otherwise), whether it is set and its 0xRRGGBB. */
    encode(record, 8, view->paper_set);
    encode(record + 8, 8, view->paper_set ? view->paper_rgb : 0);
    if (!write_name(write, user, view->paper_name) || !write(user, record, 16))
    {
        return false;
    }
    /* Then the count of artworks' inputs and of the values uses give them, and
     * each record. */
    encode(record, 8, view->input_count);
    encode(record + 8, 8, view->use_argument_count);
    if (!write(user, record, 16))
    {
        return false;
    }
    /* Artworks' inputs (LANGUAGE §12 "Inputs"): the name, then the declared artwork's owner
     * row, its kind (0 length, 1 colour, 2 paint, 3 string, 4 list, 5 choice, 6 angle, 7
     * percentage, 8 number, 9 integer, 10 boolean, 11 geometry) with bit 8 for a required one, and
     * its default as written (the type a required one names), empty when it does not fit. */
    for (size_t i = 0; i < view->input_count; ++i)
    {
        const litryn_publishing_input *input = view->inputs + i;
        if (!write_name(write, user, input->id))
        {
            return false;
        }
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_INPUT);
        encode(record, 8, input->owner);
        encode(record + 8, 8, (litryn_u64)input->kind | (input->required ? 256u : 0u));
        memcpy(record + 16, input->text, strlen(input->text));
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_INPUT))
        {
            return false;
        }
    }
    /* What each use gives its artwork's inputs: the use's node, the input's row, the value's
     * bytes in source and those bytes for the use inspector, empty when they do not fit. */
    for (size_t i = 0; i < view->use_argument_count; ++i)
    {
        const litryn_publishing_use_argument *a = view->use_arguments + i;
        memset(record, 0, LITRYN_APP_RECORD_PUBLISHING_ARGUMENT);
        encode(record, 8, view->placements[a->placement].node);
        encode(record + 8, 8, a->input);
        encode(record + 16, 8, own_start(a->value));
        encode(record + 24, 8, own_length(a->value));
        if (!a->value.source_entry)
        {
            memcpy(record + 32, a->text, strlen(a->text));
        }
        if (!write(user, record, LITRYN_APP_RECORD_PUBLISHING_ARGUMENT))
        {
            return false;
        }
    }
    return write_margins(view, write, user, record) &&
           write_commands(graph->result, view, write, user, record);
}

/* Counts the bytes a writer is given; false past SIZE_MAX. */
static bool count_bytes(void *user, const void *bytes, size_t length)
{
    (void)bytes;
    size_t *total = user;
    if (length > SIZE_MAX - *total)
    {
        return false;
    }
    *total += length;
    return true;
}

/* What a sections response writes, in order: a run of units the host holds (`from`, 1 + the
 * index of its first one there, and `count` of them), or a literal unit at logical offset `at`
 * of the sections, its bytes those of its segment where they are held (else NULL, read from the
 * sections). `index` is its first unit's in the sections' directory. */
/* A run of the host's units (from: 1 + the first's index there), or a literal unit: entry `entry`
 * of `segment`, of its kind. */
struct litryn_editor_section_span
{
    size_t from, count, at, length, index;
    const litryn_section_segment *segment;
    size_t entry;
    unsigned kind;
};

litryn_result litryn_editor_section_transport_init(litryn_editor_section_transport *t,
                                                   litryn_allocator allocator)
{
    if (!t)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *t = (litryn_editor_section_transport){.allocator = allocator};
    return LITRYN_OK;
}

static void wire_free(litryn_editor_section_transport *t)
{
    litryn_deallocate(t->allocator, t->wire, t->wire_capacity, 1);
    t->wire = NULL;
    t->wire_capacity = t->wire_length = t->wire_entries = t->span_count = 0;
}

static void held_free(litryn_editor_section_transport *t)
{
    for (size_t j = 0; j < t->sent_count; ++j)
    {
        litryn_section_segment_drop(t->sent[j]);
    }
    if (t->sent)
    {
        litryn_deallocate(t->allocator, t->sent, t->sent_count * sizeof(*t->sent),
                          _Alignof(litryn_section_segment *));
        litryn_deallocate(t->allocator, t->sent_first, t->sent_count * sizeof(size_t),
                          _Alignof(size_t));
        litryn_deallocate(t->allocator, t->sent_at, t->sent_count * sizeof(size_t),
                          _Alignof(size_t));
        litryn_deallocate(t->allocator, t->sent_table, t->sent_slots * sizeof(size_t),
                          _Alignof(size_t));
    }
    litryn_deallocate(t->allocator, t->last, t->last_length, 1);
    t->sent = NULL;
    t->sent_first = t->sent_at = t->sent_table = NULL;
    t->sent_count = t->sent_slots = 0;
    t->last = NULL;
    t->last_length = 0;
    t->held = false;
}

void litryn_editor_section_transport_reset(litryn_editor_section_transport *t)
{
    if (t)
    {
        wire_free(t);
        held_free(t);
    }
}

void litryn_editor_section_transport_destroy(litryn_editor_section_transport *t)
{
    litryn_editor_section_transport_reset(t);
    if (t)
    {
        litryn_deallocate(t->allocator, t->spans, t->span_capacity * sizeof(*t->spans),
                          _Alignof(litryn_editor_section_span));
        t->spans = NULL;
        t->span_capacity = 0;
    }
}

litryn_result litryn_editor_source_transport_init(litryn_editor_source_transport *t,
                                                  litryn_allocator allocator)
{
    if (!t || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *t = (litryn_editor_source_transport){.allocator = allocator};
    return LITRYN_OK;
}

void litryn_editor_source_transport_destroy(litryn_editor_source_transport *t)
{
    if (t)
    {
        litryn_deallocate(t->allocator, t->source, t->source_capacity, 1);
        litryn_deallocate(t->allocator, t->projection, t->projection_capacity, 1);
        litryn_deallocate(t->allocator, t->atoms, t->atom_capacity * sizeof(*t->atoms),
                          _Alignof(litryn_source_projection_atom));
        *t = (litryn_editor_source_transport){.allocator = t->allocator};
    }
}

/* Atoms read a window at a time, as the writer and the held copy need them. */
#define ATOM_WINDOW 64u

/* Of the session's atoms and the ones the host holds, how many the two lists share at their start
 * and, each moved by the change in units and bytes, at their end (EDITOR_APP "Source
 * replacements"). Both 0 when nothing is held. */
static void kept_atoms(const litryn_editor_session *s, const litryn_editor_source_transport *held,
                       size_t units, size_t length, size_t *start, size_t *end)
{
    *start = *end = 0;
    const size_t total = litryn_editor_session_projection(s).atoms;
    const size_t old = held->atom_count;
    litryn_source_projection_atom window[ATOM_WINDOW];
    bool same = true;
    while (same && *start < total && *start < old)
    {
        const size_t n = total - *start < ATOM_WINDOW ? total - *start : ATOM_WINDOW;
        if (litryn_editor_session_atoms(s, *start, n, window) != LITRYN_OK)
        {
            *start = 0;
            return;
        }
        for (size_t i = 0; same && i < n && *start < old; ++i)
        {
            const litryn_source_projection_atom *a = &held->atoms[*start];
            same = a->utf16 == window[i].utf16 && a->byte == window[i].byte &&
                   a->length == window[i].length;
            *start += same;
        }
    }
    same = true;
    while (same && *end < total - *start && *end < old - *start)
    {
        const size_t left = total - *start - *end;
        const size_t n = left < ATOM_WINDOW ? left : ATOM_WINDOW;
        if (litryn_editor_session_atoms(s, total - *end - n, n, window) != LITRYN_OK)
        {
            *end = 0;
            return;
        }
        for (size_t i = n; same && i-- > 0 && *end < old - *start;)
        {
            /* Each the same distance from the end of its own projection and source. */
            const litryn_source_projection_atom *a = &held->atoms[old - 1 - *end];
            same = a->utf16 + units == window[i].utf16 + held->units &&
                   a->byte + length == window[i].byte + held->source_length &&
                   a->length == window[i].length;
            *end += same;
        }
    }
}

/* Atoms [first, first + count) as records of three words: unit, first byte, length. */
static bool write_atoms(const litryn_editor_session *s, size_t first, size_t count,
                        litryn_editor_write_fn write, void *user)
{
    litryn_source_projection_atom window[ATOM_WINDOW];
    unsigned char records[ATOM_WINDOW * LITRYN_APP_RECORD_ATOM];
    for (size_t at = 0; at < count;)
    {
        const size_t n = count - at < ATOM_WINDOW ? count - at : ATOM_WINDOW;
        if (litryn_editor_session_atoms(s, first + at, n, window) != LITRYN_OK)
        {
            return false;
        }
        for (size_t i = 0; i < n; ++i)
        {
            encode(records + i * LITRYN_APP_RECORD_ATOM, 8, window[i].utf16);
            encode(records + i * LITRYN_APP_RECORD_ATOM + 8, 8, window[i].byte);
            encode(records + i * LITRYN_APP_RECORD_ATOM + 16, 8, window[i].length);
        }
        if (!write(user, records, n * LITRYN_APP_RECORD_ATOM))
        {
            return false;
        }
        at += n;
    }
    return true;
}

/* The session's atoms held whole, as the host now holds them; false (none held) when they cannot
 * be. */
static bool hold_atoms(litryn_editor_source_transport *t, const litryn_editor_session *s)
{
    const size_t total = litryn_editor_session_projection(s).atoms;
    if (total > t->atom_capacity)
    {
        litryn_deallocate(t->allocator, t->atoms, t->atom_capacity * sizeof(*t->atoms),
                          _Alignof(litryn_source_projection_atom));
        t->atoms = NULL;
        t->atom_capacity = 0;
        if (total > SIZE_MAX / sizeof(*t->atoms) ||
            litryn_allocate(t->allocator, total * sizeof(*t->atoms),
                            _Alignof(litryn_source_projection_atom),
                            (void **)&t->atoms) != LITRYN_OK)
        {
            return false;
        }
        t->atom_capacity = total;
    }
    t->atom_count = total;
    return litryn_editor_session_atoms(s, 0, total, t->atoms) == LITRYN_OK;
}

/* A copy of `length` bytes in *held, grown to fit; false (and nothing held) when it cannot be. */
static bool hold_copy(litryn_allocator a, unsigned char **held, size_t *capacity,
                      const unsigned char *bytes, size_t length)
{
    if (length > *capacity)
    {
        litryn_deallocate(a, *held, *capacity, 1);
        *held = NULL;
        *capacity = 0;
        if (litryn_allocate(a, length, 1, (void **)held) != LITRYN_OK)
        {
            return false;
        }
        *capacity = length;
    }
    if (length)
    {
        memcpy(*held, bytes, length);
    }
    return true;
}

static bool utf8_continuation(unsigned char byte)
{
    return (byte & 0xC0) == 0x80;
}

/* How many bytes `now` shares with `was` at its start and, not overlapping them, at its end. For
 * text, both ends fall on character boundaries of both. */
static void kept_ends(const unsigned char *was, size_t was_length, const unsigned char *now,
                      size_t now_length, bool text, size_t *start, size_t *end)
{
    const size_t limit = was_length < now_length ? was_length : now_length;
    size_t s = 0;
    while (s + 8 <= limit && !memcmp(was + s, now + s, 8))
    {
        s += 8;
    }
    while (s < limit && was[s] == now[s])
    {
        ++s;
    }
    while (text && s &&
           ((s < was_length && utf8_continuation(was[s])) ||
            (s < now_length && utf8_continuation(now[s]))))
    {
        --s;
    }
    size_t e = 0;
    while (e + 8 <= limit - s && !memcmp(was + was_length - e - 8, now + now_length - e - 8, 8))
    {
        e += 8;
    }
    while (e < limit - s && was[was_length - 1 - e] == now[now_length - 1 - e])
    {
        ++e;
    }
    while (text && e && utf8_continuation(now[now_length - e]))
    {
        --e;
    }
    *start = s;
    *end = e;
}

/* UTF-16 code units of well-formed UTF-8: one per character, two from a four-byte one; eight
 * ASCII bytes at a time. */
static size_t utf16_units(const unsigned char *text, size_t length)
{
    size_t units = 0;
    size_t i = 0;
    for (; i + 8 <= length; i += 8)
    {
        uint64_t word;
        memcpy(&word, text + i, 8);
        if (!(word & UINT64_C(0x8080808080808080)))
        {
            units += 8;
            continue;
        }
        for (size_t k = i; k < i + 8; ++k)
        {
            units += (size_t)!utf8_continuation(text[k]) + (size_t)(text[k] >= 0xF0);
        }
    }
    for (; i < length; ++i)
    {
        units += (size_t)!utf8_continuation(text[i]) + (size_t)(text[i] >= 0xF0);
    }
    return units;
}

#define SECTION_HEADER LITRYN_SECTIONS_HEADER

static litryn_u64 be64(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (unsigned i = 0; i < 8; ++i)
    {
        value = (value << 8) | p[i];
    }
    return value;
}

/* A complete output as written: a buffer, with pieces held elsewhere standing between its bytes
 * at their logical offsets, each holding its bytes. */
typedef struct pieces_view
{
    const unsigned char *buffer;
    size_t length;
    const litryn_live_piece *pieces;
    size_t piece_count;
} pieces_view;

/* A piece's bytes as they are written out: its own, or the base64 of them (4 characters a 3
 * bytes, the last group padded with '='), made a block at a time. */
static bool piece_write(const litryn_live_piece *p, litryn_editor_write_fn write, void *user)
{
    if (!p->base64)
    {
        return !p->length || write(user, p->bytes, p->length);
    }
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned char block[4096];
    size_t used = 0;
    for (size_t i = 0; i < p->base64; i += 3)
    {
        const size_t n = p->base64 - i < 3 ? p->base64 - i : 3;
        const unsigned value = (unsigned)p->bytes[i] << 16 |
                               (n > 1 ? (unsigned)p->bytes[i + 1] << 8 : 0u) |
                               (n > 2 ? (unsigned)p->bytes[i + 2] : 0u);
        block[used++] = (unsigned char)alphabet[value >> 18 & 63u];
        block[used++] = (unsigned char)alphabet[value >> 12 & 63u];
        block[used++] = (unsigned char)(n > 1 ? alphabet[value >> 6 & 63u] : '=');
        block[used++] = (unsigned char)(n > 2 ? alphabet[value & 63u] : '=');
        if (used == sizeof(block) || i + 3 >= p->base64)
        {
            if (!write(user, block, used))
            {
                return false;
            }
            used = 0;
        }
    }
    return true;
}

/* The whole output written in order from the buffer and the pieces, never joined. */
static bool pieces_stream(const pieces_view *v, litryn_editor_write_fn write, void *user)
{
    size_t logical = 0;
    size_t buffer = 0;
    for (size_t k = 0; k <= v->piece_count; ++k)
    {
        const size_t end = k < v->piece_count ? v->pieces[k].at : v->length;
        if (end > logical && !write(user, v->buffer + buffer, end - logical))
        {
            return false;
        }
        buffer += end - logical;
        logical = end;
        if (k < v->piece_count)
        {
            if (!piece_write(&v->pieces[k], write, user))
            {
                return false;
            }
            logical += v->pieces[k].length;
        }
    }
    return true;
}

/* Producer sections: their header and the segments standing for the rest, in order
 * (litryn_native_publication_sections), and their whole length with the directory. */
typedef struct sections_view
{
    const unsigned char *header;
    litryn_section_segment *const *segments;
    size_t count, entries, length;
    litryn_editor_session *session; /* Whose sections they are. */
} sections_view;

/* The bytes of entry k of s, a packet unit's made here, until the next call
 * (litryn_live_entry_bytes); NULL when they cannot be. */
static const unsigned char *entry_made(const sections_view *v, const litryn_section_segment *s,
                                       size_t k)
{
    const unsigned char *bytes = NULL;
    return litryn_editor_session_entry_bytes(v->session, s, k, &bytes) == LITRYN_OK ? bytes : NULL;
}

/* The directory the segments' entries make, written a block at a time. */
static bool directory_stream(const sections_view *v, litryn_editor_write_fn write, void *user)
{
    unsigned char block[256 * LITRYN_SECTIONS_ENTRY];
    size_t used = 0;
    for (size_t j = 0; j < v->count; ++j)
    {
        const litryn_section_segment *s = v->segments[j];
        for (size_t k = 0; k < s->count; ++k)
        {
            litryn_section_directory_entry(block + used, s->entries[k].kind, s->entries[k].length);
            used += LITRYN_SECTIONS_ENTRY;
            if (used == sizeof(block))
            {
                if (!write(user, block, used))
                {
                    return false;
                }
                used = 0;
            }
        }
    }
    return !used || write(user, block, used);
}

/* The whole sections written in order: the header, each entry's bytes (consecutive ones in one
 * write where they lie together) and the directory. */
static bool sections_stream(const sections_view *v, litryn_editor_write_fn write, void *user)
{
    if (!write(user, v->header, SECTION_HEADER))
    {
        return false;
    }
    const unsigned char *run = NULL;
    size_t run_length = 0;
    for (size_t j = 0; j < v->count; ++j)
    {
        const litryn_section_segment *s = v->segments[j];
        for (size_t k = 0; k < s->count; ++k)
        {
            const size_t length = s->entries[k].length;
            if (!length)
            {
                continue;
            }
            const unsigned char *bytes = litryn_section_entry_bytes(s, k);
            if (!bytes)
            {
                /* The run so far may lie in the bytes made last. */
                if (run_length && !write(user, run, run_length))
                {
                    return false;
                }
                run = NULL;
                run_length = 0;
                bytes = entry_made(v, s, k);
                if (!bytes)
                {
                    return false;
                }
            }
            if (run && bytes == run + run_length)
            {
                run_length += length;
                continue;
            }
            if (run_length && !write(user, run, run_length))
            {
                return false;
            }
            run = bytes;
            run_length = length;
        }
    }
    return (!run_length || write(user, run, run_length)) && directory_stream(v, write, user);
}

typedef struct copy_sink
{
    unsigned char *out;
    size_t at, length;
} copy_sink;

static bool copy_write(void *user, const void *bytes, size_t length)
{
    copy_sink *c = user;
    if (!bytes || length > c->length - c->at)
    {
        return false;
    }
    memcpy(c->out + c->at, bytes, length);
    c->at += length;
    return true;
}

/* The whole sections in one buffer of v->length bytes, for a reader that needs them contiguous.
 * False when a unit's bytes cannot be made. */
static bool sections_copy(const sections_view *v, unsigned char *out)
{
    copy_sink c = {out, 0, v->length};
    return sections_stream(v, copy_write, &c) && c.at == v->length;
}

static litryn_u64 address_hash(const void *p)
{
    return (litryn_u64)(uintptr_t)p * 0x9E3779B97F4A7C15u;
}

/* The held segment holding the host's unit h (below the units it holds), and its place there. */
static size_t sent_segment(const litryn_editor_section_transport *t, size_t h, size_t *k)
{
    size_t lo = 0;
    size_t hi = t->sent_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (t->sent_first[mid] <= h)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    *k = h - t->sent_first[lo];
    return lo;
}

static bool span_add(litryn_editor_section_transport *t, const litryn_editor_section_span *s)
{
    litryn_editor_section_span *last = t->span_count ? &t->spans[t->span_count - 1] : NULL;
    if (last && s->from && last->from && last->from + last->count == s->from)
    {
        last->count += s->count;
        last->length += s->length;
        return true;
    }
    if (t->span_count == t->span_capacity)
    {
        const size_t more = t->span_capacity ? t->span_capacity * 2 : 64;
        void *grown = NULL;
        if (more > SIZE_MAX / sizeof(*t->spans) ||
            litryn_allocate(t->allocator, more * sizeof(*t->spans),
                            _Alignof(litryn_editor_section_span), &grown) != LITRYN_OK)
        {
            return false;
        }
        if (t->span_count)
        {
            memcpy(grown, t->spans, t->span_count * sizeof(*t->spans));
        }
        litryn_deallocate(t->allocator, t->spans, t->span_capacity * sizeof(*t->spans),
                          _Alignof(litryn_editor_section_span));
        t->spans = grown;
        t->span_capacity = more;
    }
    t->spans[t->span_count++] = *s;
    return true;
}

/* An entry of the segments sent before and no longer in the sections, found by what it stands
 * for: the same bytes of the same unit, or (`by_bytes`) the same bytes. */
typedef struct entry_key
{
    litryn_u64 hash;
    size_t host; /* 1 + its index among the host's units; 0: an empty slot. */
} entry_key;

static litryn_u64 bytes_hash(const unsigned char *bytes, size_t length, unsigned kind)
{
    litryn_u64 h = 0xCBF29CE484222325u ^ kind ^ ((litryn_u64)length << 8);
    size_t i = 0;
    for (; i + 8 <= length; i += 8)
    {
        litryn_u64 v;
        memcpy(&v, bytes + i, 8);
        h = (h ^ v) * 0x100000001B3u;
        h ^= h >> 29;
    }
    for (; i < length; ++i)
    {
        h = (h ^ bytes[i]) * 0x100000001B3u;
    }
    return h | 1u;
}

static litryn_u64 unit_key(const litryn_section_entry *e)
{
    return (address_hash(e->unit) ^ ((litryn_u64)e->offset * 0xC2B2AE3D27D4EB4Fu) ^
            ((litryn_u64)e->length << 3) ^ e->kind) &
           ~(litryn_u64)1u;
}

static void key_put(entry_key *table, size_t slots, litryn_u64 hash, size_t host)
{
    size_t at = (size_t)(hash >> 7) & (slots - 1);
    while (table[at].host)
    {
        at = (at + 1) & (slots - 1);
    }
    table[at] = (entry_key){hash, host};
}

/* The bytes entry k of s is matched by, where it has any: a packet unit (kind 2), which has them
 * only while they are read (litryn_live_entry_bytes), is matched by unit alone. */
static const unsigned char *keyed_bytes(const litryn_section_segment *s, size_t k)
{
    const litryn_section_entry *e = &s->entries[k];
    return e->length && e->kind != 2 ? litryn_section_entry_bytes(s, k) : NULL;
}

/* The host's unit (1 + its index) standing for what entry k of s stands for, 0: none. */
static size_t key_find(const litryn_editor_section_transport *t, const entry_key *table,
                       size_t slots, const litryn_section_segment *s, size_t k)
{
    if (!table)
    {
        return 0;
    }
    const litryn_section_entry *e = &s->entries[k];
    const unsigned char *bytes = keyed_bytes(s, k);
    const litryn_u64 keys[2] = {e->unit ? unit_key(e) : 0,
                                bytes ? bytes_hash(bytes, e->length, e->kind) : 0};
    for (size_t i = 0; i < 2; ++i)
    {
        if (!keys[i] && i)
        {
            continue;
        }
        if (!i && !e->unit)
        {
            continue;
        }
        for (size_t at = (size_t)(keys[i] >> 7) & (slots - 1); table[at].host;
             at = (at + 1) & (slots - 1))
        {
            if (table[at].hash != keys[i])
            {
                continue;
            }
            size_t j;
            const size_t seg = sent_segment(t, table[at].host - 1, &j);
            const litryn_section_segment *o = t->sent[seg];
            const litryn_section_entry *f = &o->entries[j];
            if (f->kind != e->kind || f->length != e->length)
            {
                continue;
            }
            if (!i ? f->unit == e->unit && f->offset == e->offset
                   : (litryn_section_entry_bytes(o, j) &&
                      !memcmp(litryn_section_entry_bytes(o, j), bytes, e->length)))
            {
                return table[at].host;
            }
        }
    }
    return 0;
}

/* The wire's header and directory and the spans it writes: every literal unit is found here, so
 * wire_write cannot fail on the sections. Failure leaves the transport unused and the response is
 * sent whole. */
static bool section_wire(litryn_editor_section_transport *t, const sections_view *v)
{
    if (!t->held || !v->count || memcmp(v->header, "LITRYNU3", 8))
    {
        return false;
    }
    const size_t entries = v->entries;
    litryn_section_segment *const *list = v->segments;
    const size_t count = v->count;
    void *memory = NULL;
    void *marks = NULL;
    if (entries > (SIZE_MAX - SECTION_HEADER) / 16 ||
        litryn_allocate(t->allocator, SECTION_HEADER + entries * 16, 1, &memory) != LITRYN_OK)
    {
        return false;
    }
    wire_free(t);
    t->wire = memory;
    t->wire_capacity = SECTION_HEADER + entries * 16;
    /* Which held segments the sections keep, and what each segment of the sections is there. */
    if (litryn_allocate(t->allocator, t->sent_count + count + 1, 1, &marks) != LITRYN_OK)
    {
        wire_free(t);
        return false;
    }
    unsigned char *present = marks;
    memset(present, 0, t->sent_count + count + 1);
    unsigned char *fresh = present + t->sent_count;
    size_t dropped = 0;
    for (size_t j = 0; j < count; ++j)
    {
        fresh[j] = 1;
        for (size_t at = (size_t)(address_hash(list[j]) >> 7) & (t->sent_slots - 1);
             t->sent_table[at]; at = (at + 1) & (t->sent_slots - 1))
        {
            if (t->sent[t->sent_table[at] - 1] == list[j])
            {
                present[t->sent_table[at] - 1] = 1;
                fresh[j] = 0;
                break;
            }
        }
    }
    bool any_fresh = false;
    for (size_t j = 0; j < count; ++j)
    {
        any_fresh = any_fresh || fresh[j];
    }
    for (size_t i = 0; any_fresh && i < t->sent_count; ++i)
    {
        dropped += present[i] ? 0 : 2 * t->sent[i]->count;
    }
    /* The dropped segments' entries by what they stand for. */
    size_t slots = 16;
    while (slots / 2 < dropped && slots <= SIZE_MAX / 4 / sizeof(entry_key))
    {
        slots *= 2;
    }
    entry_key *table = NULL;
    if (dropped && litryn_allocate(t->allocator, slots * sizeof(entry_key), _Alignof(entry_key),
                                   (void **)&table) != LITRYN_OK)
    {
        litryn_deallocate(t->allocator, marks, t->sent_count + count + 1, 1);
        wire_free(t);
        return false;
    }
    if (table)
    {
        memset(table, 0, slots * sizeof(entry_key));
        for (size_t i = 0; i < t->sent_count; ++i)
        {
            const litryn_section_segment *o = t->sent[i];
            for (size_t k = 0; !present[i] && k < o->count; ++k)
            {
                const litryn_section_entry *e = &o->entries[k];
                const unsigned char *bytes = keyed_bytes(o, k);
                if (e->unit)
                {
                    key_put(table, slots, unit_key(e), t->sent_first[i] + k + 1);
                }
                if (bytes)
                {
                    key_put(table, slots, bytes_hash(bytes, e->length, e->kind),
                            t->sent_first[i] + k + 1);
                }
            }
        }
    }
    t->span_count = 0;
    memset(t->literal_units, 0, sizeof(t->literal_units));
    memset(t->literal_bytes, 0, sizeof(t->literal_bytes));
    bool failed = false;
    size_t at = SECTION_HEADER;
    size_t index = 0;
    size_t written = SECTION_HEADER;
    for (size_t j = 0; j < count && !failed; ++j)
    {
        const litryn_section_segment *s = list[j];
        if (!fresh[j])
        {
            size_t i = 0;
            for (size_t a = (size_t)(address_hash(s) >> 7) & (t->sent_slots - 1); t->sent_table[a];
                 a = (a + 1) & (t->sent_slots - 1))
            {
                if (t->sent[t->sent_table[a] - 1] == s)
                {
                    i = t->sent_table[a] - 1;
                    break;
                }
            }
            const litryn_editor_section_span span = {.from = t->sent_first[i] + 1,
                                                     .count = s->count,
                                                     .at = at,
                                                     .length = s->length,
                                                     .index = index};
            failed = !span_add(t, &span);
            at += s->length;
            index += s->count;
            continue;
        }
        for (size_t k = 0; k < s->count && !failed; ++k)
        {
            const litryn_section_entry *e = &s->entries[k];
            size_t host = key_find(t, table, slots, s, k);
            /* An empty unit after a run, where the host's next unit is an empty one of its kind,
             * joins the run: runs are not cut by the empty units between a page's. */
            litryn_editor_section_span *last = t->span_count ? &t->spans[t->span_count - 1] : NULL;
            if (!host && !e->length && last && last->from)
            {
                const size_t next = last->from - 1 + last->count;
                size_t place;
                const size_t seg =
                    next < t->sent_first[t->sent_count - 1] + t->sent[t->sent_count - 1]->count
                        ? sent_segment(t, next, &place)
                        : SIZE_MAX;
                if (seg != SIZE_MAX && !t->sent[seg]->entries[place].length &&
                    t->sent[seg]->entries[place].kind == e->kind)
                {
                    host = next + 1;
                }
            }
            litryn_editor_section_span span = {
                .at = at, .length = e->length, .index = index, .kind = e->kind};
            if (host)
            {
                span.from = host;
                span.count = 1;
            }
            else
            {
                span.segment = s;
                span.entry = k;
                written += e->length;
                t->literal_units[e->kind < 6 ? e->kind : 0] += 1;
                t->literal_bytes[e->kind < 6 ? e->kind : 0] += e->length;
            }
            failed = !span_add(t, &span);
            at += e->length;
            ++index;
        }
    }
    litryn_deallocate(t->allocator, marks, t->sent_count + count + 1, 1);
    if (table)
    {
        litryn_deallocate(t->allocator, table, slots * sizeof(entry_key), _Alignof(entry_key));
    }
    /* Under verify every reference's bytes are compared with the held sections. */
    unsigned char *now = NULL;
    if (!failed && t->verify)
    {
        failed = litryn_allocate(t->allocator, v->length, 1, (void **)&now) != LITRYN_OK ||
                 !sections_copy(v, now);
    }
    for (size_t i = 0; !failed && t->verify && i < t->span_count; ++i)
    {
        const litryn_editor_section_span *span = &t->spans[i];
        if (!span->from)
        {
            continue;
        }
        size_t k;
        const size_t seg = sent_segment(t, span->from - 1, &k);
        size_t old = t->sent_at[seg];
        for (size_t q = 0; q < k; ++q)
        {
            old += t->sent[seg]->entries[q].length;
        }
        if (span->at > v->length || span->length > v->length - span->at || !t->last ||
            old > t->last_length || span->length > t->last_length - old ||
            memcmp(now + span->at, t->last + old, span->length))
        {
            ++t->verify_failures;
            failed = true;
        }
    }
    if (now)
    {
        litryn_deallocate(t->allocator, now, v->length, 1);
    }
    if (failed)
    {
        wire_free(t);
        return false;
    }
    unsigned char *out = t->wire;
    memcpy(out, "LITRYNR1", 8);
    memcpy(out + 8, v->header + 8, SECTION_HEADER - 8);
    size_t wired = 0;
    for (size_t i = 0; i < t->span_count; ++i, ++wired)
    {
        const litryn_editor_section_span *span = &t->spans[i];
        unsigned char *entry = out + SECTION_HEADER + wired * 16;
        if (!span->from)
        {
            litryn_section_directory_entry(entry, span->kind, span->length);
            continue;
        }
        encode(entry, 6, span->from);
        entry[6] = entry[7] = 0xFFu;
        encode(entry + 8, 8, span->count);
    }
    encode(out + 40, 8, (litryn_u64)wired * 16u);
    t->wire_entries = wired;
    t->wire_length = written + wired * 16;
    return true;
}

/* The wire section_wire prepared: its header, each literal unit's bytes in order (consecutive
 * ones in one write where they lie together) and its directory. */
static bool wire_write(const litryn_editor_section_transport *t, const sections_view *v,
                       litryn_editor_write_fn write, void *user)
{
    if (!write(user, t->wire, SECTION_HEADER))
    {
        return false;
    }
    const unsigned char *run = NULL;
    size_t run_length = 0;
    for (size_t i = 0; i < t->span_count; ++i)
    {
        const litryn_editor_section_span *span = &t->spans[i];
        if (span->from || !span->length)
        {
            continue;
        }
        const unsigned char *unit = litryn_section_entry_bytes(span->segment, span->entry);
        if (!unit)
        {
            /* The run so far may lie in the bytes made last: it is written first. */
            if (run_length && !write(user, run, run_length))
            {
                return false;
            }
            run = NULL;
            run_length = 0;
            unit = entry_made(v, span->segment, span->entry);
            if (!unit)
            {
                return false;
            }
        }
        if (run && unit == run + run_length)
        {
            run_length += span->length;
        }
        else
        {
            if (run_length && !write(user, run, run_length))
            {
                return false;
            }
            run = unit;
            run_length = span->length;
        }
    }
    return (!run_length || write(user, run, run_length)) &&
           write(user, t->wire + SECTION_HEADER, t->wire_entries * 16);
}

/* Keeps what the next response refers to: the segments the host now holds, and with verify the
 * whole sections. Failure holds nothing, so the next response is sent whole. */
static void section_hold(litryn_editor_section_transport *t, const sections_view *v)
{
    held_free(t);
    const size_t count = v->count;
    if (!count || count > SIZE_MAX / 4 / sizeof(size_t))
    {
        return;
    }
    size_t slots = 16;
    while (slots / 2 < count)
    {
        slots *= 2;
    }
    void *sent = NULL;
    void *first = NULL;
    void *starts = NULL;
    void *table = NULL;
    void *l = NULL;
    if (litryn_allocate(t->allocator, count * sizeof(*t->sent), _Alignof(litryn_section_segment *),
                        &sent) != LITRYN_OK ||
        litryn_allocate(t->allocator, count * sizeof(size_t), _Alignof(size_t), &first) !=
            LITRYN_OK ||
        litryn_allocate(t->allocator, count * sizeof(size_t), _Alignof(size_t), &starts) !=
            LITRYN_OK ||
        litryn_allocate(t->allocator, slots * sizeof(size_t), _Alignof(size_t), &table) !=
            LITRYN_OK ||
        (t->verify && litryn_allocate(t->allocator, v->length, 1, &l) != LITRYN_OK))
    {
        litryn_deallocate(t->allocator, sent, sent ? count * sizeof(*t->sent) : 0,
                          _Alignof(litryn_section_segment *));
        litryn_deallocate(t->allocator, first, first ? count * sizeof(size_t) : 0,
                          _Alignof(size_t));
        litryn_deallocate(t->allocator, starts, starts ? count * sizeof(size_t) : 0,
                          _Alignof(size_t));
        litryn_deallocate(t->allocator, table, table ? slots * sizeof(size_t) : 0,
                          _Alignof(size_t));
        return;
    }
    t->sent = sent;
    t->sent_first = first;
    t->sent_at = starts;
    t->sent_table = table;
    t->sent_count = count;
    t->sent_slots = slots;
    memset(table, 0, slots * sizeof(size_t));
    size_t index = 0;
    size_t at = SECTION_HEADER;
    for (size_t j = 0; j < count; ++j)
    {
        litryn_section_segment *s = v->segments[j];
        litryn_section_segment_hold(s);
        t->sent[j] = s;
        t->sent_first[j] = index;
        t->sent_at[j] = at;
        index += s->count;
        at += s->length;
        size_t a = (size_t)(address_hash(s) >> 7) & (slots - 1);
        while (t->sent_table[a])
        {
            a = (a + 1) & (slots - 1);
        }
        t->sent_table[a] = j + 1;
    }
    if (l && !sections_copy(v, l))
    {
        litryn_deallocate(t->allocator, l, v->length, 1);
        l = NULL;
        held_free(t);
        return;
    }
    if (l)
    {
        t->last = l;
        t->last_length = v->length;
    }
    t->held = true;
}

/* The preflight header, then each story's flags in bounded chunks. */
static bool preflight_write(const litryn_native_preflight *preflight, const unsigned char *header,
                            size_t length, litryn_editor_write_fn write, void *user)
{
    if (!length)
    {
        return true;
    }
    if (!write(user, header, LITRYN_APP_RECORD_PREFLIGHT_HEADER))
    {
        return false;
    }
    unsigned char chunk[64 * LITRYN_APP_RECORD_PREFLIGHT_STORY];
    for (size_t i = 0; i < preflight->stories;)
    {
        size_t n = 0;
        for (; i < preflight->stories && n < 64; ++i, ++n)
        {
            encode(chunk + n * LITRYN_APP_RECORD_PREFLIGHT_STORY, 8, preflight->flags[i]);
        }
        if (!write(user, chunk, n * LITRYN_APP_RECORD_PREFLIGHT_STORY))
        {
            return false;
        }
    }
    return true;
}

/* Bytes `length` takes padded to eight. */
static size_t padded(size_t length)
{
    return length + (8 - length % 8) % 8;
}

/* Problems read from the session's list at a time. */
#define PROBLEM_WINDOW 64

/* The problem records, LITRYN_APP_RECORD_PROBLEM bytes each, in windows of the session's list;
 * then each one's note (litryn_editor_session_problem_note), its bytes padded to eight, in the
 * same order. The window is the caller's: one is enough of its frame (VALIDATION "Stack"). */
static bool write_problems(const litryn_editor_session *s, const litryn_live_report *report,
                           size_t count, litryn_editor_problem problems[PROBLEM_WINDOW],
                           litryn_editor_write_fn write, void *user)
{
    unsigned char record[LITRYN_APP_RECORD_PROBLEM];
    char room[LITRYN_EDITOR_PROBLEM_NOTE_BYTES];
    for (size_t at = 0; at < count;)
    {
        const size_t got =
            litryn_editor_session_problems_from(s, report, at, problems, PROBLEM_WINDOW);
        if (!got || got > count - at)
        {
            return false;
        }
        for (size_t i = 0; i < got; ++i)
        {
            encode(record, 8, problems[i].code);
            encode(record + 8, 8, problems[i].from);
            encode(record + 16, 8, problems[i].to);
            /* Its page mark (EDITOR_APP "Response payloads"): page and frame, all ones for
             * none, then its box. */
            encode(record + 24, 8, problems[i].marked ? problems[i].page : UINT64_MAX);
            encode(record + 32, 8,
                   problems[i].marked && problems[i].frame != SIZE_MAX ? problems[i].frame
                                                                       : UINT64_MAX);
            for (size_t k = 0; k < 4; ++k)
            {
                encode(record + 40 + 8 * k, 8,
                       problems[i].marked ? (litryn_u64)problems[i].box[k] : 0);
            }
            /* The command it is about, all ones for none, and what stands in its place. */
            encode(record + 72, 8,
                   problems[i].command != SIZE_MAX ? problems[i].command : UINT64_MAX);
            encode(record + 80, 8, (litryn_u64)problems[i].stands);
            /* Its note's length in bytes, 0 for none. */
            encode(record + 88, 8,
                   strlen(litryn_editor_session_problem_note(s, &problems[i], room, sizeof(room))));
            if (!write(user, record, sizeof(record)))
            {
                return false;
            }
        }
        at += got;
    }
    for (size_t at = 0; at < count;)
    {
        const size_t got =
            litryn_editor_session_problems_from(s, report, at, problems, PROBLEM_WINDOW);
        if (!got || got > count - at)
        {
            return false;
        }
        for (size_t i = 0; i < got; ++i)
        {
            static const char padding[8] = {0};
            const char *const note =
                litryn_editor_session_problem_note(s, &problems[i], room, sizeof(room));
            const size_t length = strlen(note);
            if (length &&
                (!write(user, note, length) || !write(user, padding, padded(length) - length)))
            {
                return false;
            }
        }
        at += got;
    }
    return true;
}

static bool
write_response(litryn_editor_session *s, litryn_u64 operation, litryn_u64 document,
               litryn_result result, const litryn_editor_receipt *receipt,
               const litryn_live_report *report, bool paint, size_t live_bytes, size_t peak_bytes,
               const void *clipboard, size_t clipboard_length, const litryn_live_resource *resource,
               const litryn_vector *facts, const litryn_native_preflight *preflight,
               const litryn_vector *proof, const litryn_publishing_report *graph,
               const litryn_publishing_view *view, const litryn_editor_composition_state *queried,
               litryn_editor_section_transport *transport, litryn_editor_source_transport *sources,
               litryn_editor_write_fn write, void *user)
{
    const litryn_live_state state = litryn_editor_session_state(s);
    const litryn_editor_checkpoint_info checkpoints = litryn_editor_session_checkpoints(s);
    const litryn_source_history_info history = litryn_editor_session_history(s);
    const litryn_source_projection_info projection = litryn_editor_session_projection(s);
    size_t whole_length = 0;
    const unsigned char *whole = litryn_editor_session_bytes(s, &whole_length);
    /* Of the source and the projection, what lies between the parts kept from the last
     * response's (EDITOR_APP "Source replacements"). */
    const bool replaces = sources && sources->replaces && sources->held;
    size_t source_start = 0;
    size_t source_end = 0;
    size_t text_start = 0;
    size_t text_end = 0;
    if (replaces)
    {
        kept_ends(sources->source, sources->source_length, whole, whole_length, false,
                  &source_start, &source_end);
        kept_ends(sources->projection, sources->projection_length, projection.text,
                  projection.text_bytes, true, &text_start, &text_end);
    }
    size_t atoms_start = 0;
    size_t atoms_end = 0;
    if (replaces)
    {
        kept_atoms(s, sources, projection.utf16_length, whole_length, &atoms_start, &atoms_end);
    }
    const size_t atoms_sent = projection.atoms - atoms_start - atoms_end;
    const unsigned char *source = whole + source_start;
    const size_t source_length = whole_length - source_start - source_end;
    const unsigned char *text = projection.text + text_start;
    const size_t text_length = projection.text_bytes - text_start - text_end;
    litryn_live_snapshot snapshot = {0};
    if (paint && litryn_editor_session_snapshot(s, &snapshot) != LITRYN_OK)
    {
        snapshot = (litryn_live_snapshot){0};
    }
    sections_view sections = {0};
    if (snapshot.segment_count && snapshot.html_length == SECTION_HEADER)
    {
        sections = (sections_view){.header = snapshot.html,
                                   .segments = snapshot.segments,
                                   .count = snapshot.segment_count,
                                   .length = snapshot.sections_length,
                                   .session = s};
        for (size_t j = 0; j < sections.count; ++j)
        {
            sections.entries += sections.segments[j]->count;
        }
    }
    const pieces_view complete = {.buffer = snapshot.html,
                                  .length = snapshot.sections_length,
                                  .pieces = snapshot.pieces,
                                  .piece_count = snapshot.piece_count};
    /* Sections go out as the wire's literal units, or whole from their segments; a complete
     * output from its buffer and pieces: none is copied into one buffer first. A packet unit
     * without its bytes is made as the writer reaches it (entry_made). */
    bool wired = false;
    bool segmented = false;
    bool pieced = false;
    if (transport && sections.count && section_wire(transport, &sections))
    {
        wired = true;
        snapshot.html_length = transport->wire_length;
    }
    else if (sections.count)
    {
        segmented = true;
        snapshot.html_length = sections.length;
    }
    else if (complete.piece_count)
    {
        pieced = true;
        snapshot.html_length = complete.length;
    }
    /* The verify control found a reference whose bytes differ: nothing is sent. */
    if (transport && transport->verify_failures)
    {
        return false;
    }
    if (snapshot.revision != state.revision)
    {
        wired = segmented = pieced = false;
        snapshot = (litryn_live_snapshot){0};
        sections = (sections_view){0};
    }
    /* Every problem, read in windows (DEVELOPMENT "No artificial limits"): counted here, written in
     * order below. */
    litryn_editor_problem problems[PROBLEM_WINDOW];
    size_t problem_count = 0;
    size_t notes_length = 0; /* Their notes, each padded to eight. */
    char room[LITRYN_EDITOR_PROBLEM_NOTE_BYTES];
    for (size_t got = PROBLEM_WINDOW; got == PROBLEM_WINDOW; problem_count += got)
    {
        got =
            litryn_editor_session_problems_from(s, report, problem_count, problems, PROBLEM_WINDOW);
        for (size_t i = 0; i < got; ++i)
        {
            notes_length += padded(
                strlen(litryn_editor_session_problem_note(s, &problems[i], room, sizeof(room))));
        }
    }
    const size_t diagnostic = report->document.runtime.diagnostic_length;
    litryn_editor_composition_state composition = {0};
    if (receipt->composition && litryn_app_field_carried(LITRYN_APP_FIELD_SCOPE_PARAGRAPHS,
                                                         (unsigned)operation, result == LITRYN_OK))
    {
        composition = *receipt->composition;
    }
    if (queried)
    {
        composition = *queried; /* The caller's, which it gives back. */
    }
    /* The graph's length is what writing it gives: its names make it no fixed size. */
    size_t graph_length = 0;
    if (graph && !write_publishing(graph, view, count_bytes, &graph_length))
    {
        return false;
    }
    /* Graph queries share the existing artifact budget, never a larger frame. */
    if (graph_length > SIZE_MAX - snapshot.html_length ||
        clipboard_length > SIZE_MAX - snapshot.html_length - graph_length ||
        (!clipboard && clipboard_length))
    {
        return false;
    }
    const size_t resource_length = resource ? 32 + resource->length : 0;
    if ((resource && (!resource->bytes || !resource->length)) ||
        resource_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length)
    {
        return false;
    }
    /* JSON queries answer through the same query-payload vector, on their own wire field. */
    const bool json =
        litryn_app_field_carried(LITRYN_APP_FIELD_JSON_LENGTH, (unsigned)operation, true);
    const size_t json_length = json && facts ? facts->length : 0;
    const size_t facts_length = !json && facts ? facts->length : 0;
    if ((facts && !json &&
         (!facts->data || facts_length < 56 || facts->element_size != 1 ||
          memcmp(facts->data, "LTF1LE\0", 8))) ||
        (json && facts && (!facts->data || !json_length || facts->element_size != 1)) ||
        facts_length > SIZE_MAX - json_length ||
        facts_length + json_length >
            SIZE_MAX - snapshot.html_length - graph_length - clipboard_length - resource_length)
    {
        return false;
    }
    /* The header here; each story's record is written as the response is (preflight_write). */
    unsigned char preflight_bytes[LITRYN_APP_RECORD_PREFLIGHT_HEADER] = {0};
    size_t preflight_length = 0;
    if (preflight)
    {
        if (preflight->pages > LITRYN_PUBLISHING_PAGE_NUMBERS ||
            (preflight->stories && !preflight->flags) ||
            preflight->stories >
                (SIZE_MAX - LITRYN_APP_RECORD_PREFLIGHT_HEADER) / LITRYN_APP_RECORD_PREFLIGHT_STORY)
        {
            return false;
        }
        size_t blocked = 0;
        for (size_t i = 0; i < preflight->stories; ++i)
        {
            const unsigned flags = preflight->flags[i];
            if (flags & ~(unsigned)(LITRYN_NATIVE_PROOF_OVERSET | LITRYN_NATIVE_PROOF_UNPLACED |
                                    LITRYN_NATIVE_PROOF_PROBLEM))
            {
                return false;
            }
            blocked += flags != 0;
        }
        if (blocked != preflight->blocked)
        {
            return false;
        }
        encode(preflight_bytes, 8, 1);
        encode(preflight_bytes + 8, 8, preflight->pages);
        encode(preflight_bytes + 16, 8, preflight->stories);
        encode(preflight_bytes + 24, 8, blocked);
        preflight_length = LITRYN_APP_RECORD_PREFLIGHT_HEADER +
                           preflight->stories * LITRYN_APP_RECORD_PREFLIGHT_STORY;
    }
    const size_t proof_length = proof ? proof->length : 0;
    /* A proof answers with its file or its refusal (litryn_editor_session_proof); PDF/X-4 also with
     * its file after its warnings (litryn_editor_session_proof_pdfx). */
    const unsigned char *head = proof && proof->data ? proof->data : NULL;
    /* The warning count is read only from a PDF/X-4 warnings answer, after its 8-byte tag. */
    const litryn_u64 warned = operation == LITRYN_APP_OP_PROOF_PDFX && head && proof_length >= 16 &&
                                      !memcmp(head, "LTXW1\0\0\0", 8)
                                  ? be64(head + 8)
                                  : 0;
    /* Reflowable output answers with what it holds as text only, then its archive. */
    const bool reflowable =
        operation == LITRYN_APP_OP_PROOF_EPUB || operation == LITRYN_APP_OP_PROOF_HTML;
    const bool proof_known =
        head && proof_length >= 8 &&
        ((!memcmp(head, "LTXR1\0\0\0", 8) && (proof_length - 8) % 24 == 0) ||
         (reflowable ? proof_length >= 20 && !memcmp(head, "LTXA1\0\0\0", 8) &&
                           !memcmp(head + 16, "PK\3\4", 4)
          : operation == LITRYN_APP_OP_PROOF_PDFX
              ? !memcmp(head, "%PDF-1.6", 8) || (!memcmp(head, "LTXW1\0\0\0", 8) && warned >= 1 &&
                                                 warned <= 64 && proof_length >= 24 + warned * 32 &&
                                                 !memcmp(head + 16 + warned * 32, "%PDF-1.6", 8))
              : !memcmp(head, operation == LITRYN_APP_OP_PROOF_PDF ? "%PDF-1.7" : "<svg xml", 8)));
    if ((proof && (proof->element_size != 1 || !proof_known)) ||
        preflight_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length -
                               resource_length - facts_length ||
        proof_length > SIZE_MAX - snapshot.html_length - graph_length - clipboard_length -
                           resource_length - facts_length - preflight_length)
    {
        return false;
    }
    /* The frame's length is four bytes: a representation width, not a budget (DEVELOPMENT "No
     * artificial limits"). Every part is checked against what remains, so the sum cannot wrap. */
    if (atoms_sent > UINT32_MAX / LITRYN_APP_RECORD_ATOM)
    {
        return false;
    }
    const size_t parts[] = {preflight_length,
                            proof_length,
                            facts_length,
                            json_length,
                            resource_length,
                            clipboard_length,
                            graph_length,
                            LITRYN_APP_RESPONSE_HEADER,
                            source_length,
                            text_length,
                            atoms_sent * LITRYN_APP_RECORD_ATOM,
                            snapshot.html_length,
                            diagnostic,
                            problem_count * LITRYN_APP_RECORD_PROBLEM,
                            notes_length,
                            composition.language.length,
                            report->line_usage_count * LITRYN_APP_RECORD_LINE};
    size_t total = 0;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i)
    {
        if (parts[i] > UINT32_MAX - total)
        {
            return false;
        }
        total += parts[i];
    }
    unsigned char header[LITRYN_APP_RESPONSE_HEADER + 4] = {0};
    encode(header, 4, total);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PUBLISHING_LENGTH * 8, 8, graph_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_CLIPBOARD_LENGTH * 8, 8, clipboard_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FILES_GENERATION * 8, 8,
           litryn_editor_session_files_generation(s));
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_RESOURCE_LENGTH * 8, 8, resource_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FACTS_LENGTH * 8, 8, facts_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_JSON_LENGTH * 8, 8, json_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PREFLIGHT_LENGTH * 8, 8, preflight_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PROOF_LENGTH * 8, 8, proof_length);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PROBLEM_NOTES_LENGTH * 8, 8, notes_length);
    /* Automatic continuation outcome of the publication this response reports. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_OUTCOME * 8, 8, report->flow_outcome);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_FAILED * 8, 8,
           report->flow_failed == SIZE_MAX ? UINT64_MAX : report->flow_failed);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_PASSES * 8, 8, report->flow_passes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FLOW_UNPLACED * 8, 8, report->flow_unplaced);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_TREE_REFUSAL * 8, 8, receipt->tree_refusal);
    /* An Open with files names the file it refused, one-based; zero otherwise. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_REFUSED_FILE * 8, 8, receipt->refused_file);
    /* A refused visual edit's named reason: 1, across a table cell's edge. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_EDIT_REFUSAL * 8, 8, receipt->edit_refusal);
    /* A refused image file's problem: 3000 and its hint, zero otherwise. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_REFUSAL_PROBLEM * 8, 8, receipt->refusal_problem);
    /* A copy's source, the last of the clipboard's bytes, and why a paste's is not in the document
     * and what of it is the reason. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_CLIPBOARD_SOURCE * 8, 8,
           clipboard_length ? receipt->copied_source : 0);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PASTE_REASON * 8, 8,
           (litryn_u64)receipt->paste.reason | (litryn_u64)receipt->paste.problem << 8);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PASTE_FROM * 8, 8, receipt->paste.start);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PASTE_TO * 8, 8,
           receipt->paste.start + receipt->paste.length);
    /* Fit and Extend: outcome, added pages and compositions run, one byte each. */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FIT_RESULT * 8, 8,
           (litryn_u64)receipt->fit_outcome | (litryn_u64)receipt->fit_added << 8 |
               (litryn_u64)receipt->fit_probes << 16);
    const litryn_u64 scope[] = {composition.paragraphs, composition.mixed, composition.scope_mixed,
                                composition.style, composition.style_mixed};
    for (size_t i = 0; i < 5; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SCOPE_PARAGRAPHS + i) * 8, 8, scope[i]);
    }
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SCOPE_FIELD_0 + i) * 8, 8, composition.scopes[i]);
    }
    const litryn_composition_spec *cp = &composition.spec;
    const litryn_u64 fields[] = {
        [LITRYN_APP_FIELD_VERSION] = LITRYN_APP_VERSION,
        [LITRYN_APP_FIELD_OPERATION] = operation,
        [LITRYN_APP_FIELD_DOCUMENT] = document,
        [LITRYN_APP_FIELD_SEQUENCE] = receipt->sequence,
        [LITRYN_APP_FIELD_REVISION] = state.revision,
        [LITRYN_APP_FIELD_STATUS] = result,
        [LITRYN_APP_FIELD_COMMITTED] = receipt->update.committed,
        [LITRYN_APP_FIELD_DERIVED_STATUS] = receipt->update.derived_status,
        [LITRYN_APP_FIELD_CONTENT] = history.content,
        [LITRYN_APP_FIELD_CURSOR] = history.cursor,
        [LITRYN_APP_FIELD_STEPS] = history.steps,
        [LITRYN_APP_FIELD_TRUNCATED] = history.truncated,
        [LITRYN_APP_FIELD_HIGH_WATER] = litryn_editor_session_sequence(s),
        [LITRYN_APP_FIELD_UNITS] = projection.utf16_length,
        [LITRYN_APP_FIELD_EOL] = litryn_editor_session_eol(s),
        [LITRYN_APP_FIELD_BOM] = projection.bom,
        [LITRYN_APP_FIELD_SOURCE_LENGTH] = source_length,
        [LITRYN_APP_FIELD_PROJECTION_LENGTH] = text_length,
        [LITRYN_APP_FIELD_PAINT_LENGTH] = snapshot.html_length,
        [LITRYN_APP_FIELD_PHASE] = report->phase,
        [LITRYN_APP_FIELD_RENDER_STATUS] = report->status,
        [LITRYN_APP_FIELD_ATTEMPT] = report->attempt,
        [LITRYN_APP_FIELD_PUBLICATION] = report->publication,
        [LITRYN_APP_FIELD_GENERATION] = report->generation,
        [LITRYN_APP_FIELD_ORIGIN_START] = report->native_origin_start,
        [LITRYN_APP_FIELD_ORIGIN_LENGTH] = report->native_origin_length,
        /* 1 is an explicit grant; 2 means nothing here can execute. */
        [LITRYN_APP_FIELD_TRUSTED] = litryn_editor_session_trusted(s)      ? 1u
                                     : litryn_editor_session_authorized(s) ? 2u
                                                                           : 0u,
        [LITRYN_APP_FIELD_ACK_REVISION] = receipt->update.revision,
        [LITRYN_APP_FIELD_ACK_CONTENT] = receipt->content,
        [LITRYN_APP_FIELD_REPLAYED] = receipt->replayed,
        [LITRYN_APP_FIELD_LIVE_BYTES] = live_bytes,
        [LITRYN_APP_FIELD_PEAK_BYTES] = peak_bytes,
        [LITRYN_APP_FIELD_DIAGNOSTIC_LENGTH] = diagnostic,
        [LITRYN_APP_FIELD_DOCUMENT_OUTCOME] = report->document.outcome,
        [LITRYN_APP_FIELD_FORMAT_STATE] = receipt->format.state,
        [LITRYN_APP_FIELD_FORMAT_FLAGS] =
            (receipt->format.set_on ? 1u : 0u) | (receipt->format.set_off ? 2u : 0u),
        [LITRYN_APP_FIELD_FORMAT_REASON] = receipt->format.reason,
        [LITRYN_APP_FIELD_SELECTION_FROM] = receipt->selection_from,
        [LITRYN_APP_FIELD_SELECTION_TO] = receipt->selection_to,
        [LITRYN_APP_FIELD_HAS_SELECTION] = receipt->has_selection,
        [LITRYN_APP_FIELD_SNAPSHOT] = receipt->snapshot,
        [LITRYN_APP_FIELD_SAVED] = checkpoints.saved,
        [LITRYN_APP_FIELD_EXPORTED] = checkpoints.exported,
        [LITRYN_APP_FIELD_SAVED_REVISION] = checkpoints.saved_revision,
        [LITRYN_APP_FIELD_EXPORTED_REVISION] = checkpoints.exported_revision,
        [LITRYN_APP_FIELD_CHECKPOINT_BYTES] = checkpoints.storage_bytes,
        [LITRYN_APP_FIELD_PROBLEM_COUNT] = problem_count,
        [LITRYN_APP_FIELD_REVEAL_EPOCH] = receipt->reveal.epoch,
        [LITRYN_APP_FIELD_REVEAL_GENERATION] = receipt->reveal.generation,
        [LITRYN_APP_FIELD_REVEAL_REVISION] = receipt->reveal.revision,
        [LITRYN_APP_FIELD_REVEAL_ATTEMPT] = receipt->reveal.attempt,
        [LITRYN_APP_FIELD_REVEAL_PUBLICATION] = receipt->reveal.publication,
        [LITRYN_APP_FIELD_REVEAL_EVALUATION] = receipt->reveal.evaluation,
        [LITRYN_APP_FIELD_REVEAL_RESOURCES] = receipt->reveal.resources,
        [LITRYN_APP_FIELD_REVEAL_TARGET] = receipt->reveal.target,
        [LITRYN_APP_FIELD_REVEAL_ANCHOR] = receipt->reveal.anchor,
        [LITRYN_APP_FIELD_REVEAL_FOCUS] = receipt->reveal.focus,
        [LITRYN_APP_FIELD_REVEAL_PAGE] = receipt->reveal_page,
        [LITRYN_APP_FIELD_REPEATED] = receipt->repeated,
        [LITRYN_APP_FIELD_PATCH_FROM] = receipt->patch.from,
        [LITRYN_APP_FIELD_PATCH_TO] = receipt->patch.to,
        [LITRYN_APP_FIELD_PATCH_INSERTED] = receipt->patch.inserted,
        [LITRYN_APP_FIELD_PATCH_VISITS] = receipt->patch.visited_bytes};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        encode(header + 4 + i * 8, 8, fields[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_HISTORY_OBJECT * 8, 8, receipt->history_object);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_WRITTEN_OBJECT_START * 8, 8,
           receipt->written_object_start);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PROVISIONAL * 8, 8, history.provisional);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_FORMATS_KEPT * 8, 8, receipt->formats_kept);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_ATOMS_KEPT_START * 8, 8, atoms_start);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_ATOMS_KEPT_END * 8, 8, atoms_end);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_ATOM_COUNT * 8, 8, atoms_sent);
    /* The kept end's units are what the kept start and the carried text leave. */
    const size_t units_start = replaces ? utf16_units(projection.text, text_start) : 0;
    const size_t units_end =
        replaces ? projection.utf16_length - units_start - utf16_units(text, text_length) : 0;
    const litryn_u64 kept[] = {replaces, source_start, source_end, text_start,
                               text_end, units_start,  units_end};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_SOURCE_REPLACES + i) * 8, 8, kept[i]);
    }
    const litryn_u64 settings[] = {
        cp->present, cp->optimized,
        /* 0 start, 1 justify, 2 center, 3 end, 4 center-justify, 5 full-justify, 6 end-justify
         * (litryn_composition_value). */
        (litryn_u64)litryn_composition_value(cp, LITRYN_COMPOSITION_ALIGNMENT), cp->hyphenation,
        /* Each range's min, desired and max as absolute signed parts, two's complement. */
        (litryn_u64)(litryn_i64)cp->word_spacing[0], (litryn_u64)(litryn_i64)cp->word_spacing[1],
        (litryn_u64)(litryn_i64)cp->word_spacing[2], (litryn_u64)(litryn_i64)cp->glyph_scaling[0],
        (litryn_u64)(litryn_i64)cp->glyph_scaling[1], (litryn_u64)(litryn_i64)cp->glyph_scaling[2],
        (litryn_u64)(litryn_i64)cp->letter_spacing[0],
        (litryn_u64)(litryn_i64)cp->letter_spacing[1],
        (litryn_u64)(litryn_i64)cp->letter_spacing[2],
        /* 0 from its text, 1 ltr, 2 rtl. */
        (litryn_u64)cp->direction, cp->protrusion, composition.outcome, composition.specified,
        composition.revealable,
#ifdef LITRYN_TEXT_LIANG
        7};
#elif defined(LITRYN_TEXT_OPTIMIZER)
        3};
#else
        1};
#endif
    for (size_t i = 0; i < sizeof(settings) / sizeof(*settings); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_COMPOSITION_PRESENT + i) * 8, 8, settings[i]);
    }
    /* 0 paragraph, 1 line (LANGUAGE §6). */
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMPOSITION_COMPOSER * 8, 8, cp->composer);
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        /* Origins 16 to 19 follow the first sixteen's words elsewhere in the header, and 20 past
         * the composer's. */
        const size_t field = i < 16   ? LITRYN_APP_FIELD_COMPOSITION_ORIGIN_0_FROM + 2 * i
                             : i < 20 ? LITRYN_APP_FIELD_COMPOSITION_ORIGIN_16_FROM + 2 * (i - 16)
                                      : LITRYN_APP_FIELD_COMPOSITION_ORIGIN_20_FROM + 2 * (i - 20);
        encode(header + 4 + field * 8, 8, composition.from[i]);
        encode(header + 4 + (field + 1) * 8, 8, composition.to[i]);
    }
    for (size_t i = 0; i < sizeof(cp->scoring) / sizeof(*cp->scoring); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_COMPOSITION_SCORE_0 + i) * 8, 8, cp->scoring[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SELECTED_LINES * 8, 8, report->selected_lines);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_ADJUSTED_SPACES * 8, 8, report->adjusted_spaces);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMPOSITION_CONFIGURED * 8, 8,
           report->composition_configured);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMPOSITION_UNAVAILABLE * 8, 8,
           report->composition_unavailable);
    const litryn_u64 optimizer[] = {report->optimized, report->optimizer_states,
                                    report->optimizer_edges, report->optimizer_certified,
                                    report->optimizer_exact};
    for (size_t i = 0; i < sizeof(optimizer) / sizeof(*optimizer); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_OPTIMIZED + i) * 8, 8, optimizer[i]);
    }
    const litryn_u64 language_fields[] = {composition.language.present,
                                          composition.language.outcome,
                                          composition.language.length,
                                          composition.language_revealable,
                                          composition.language_from,
                                          composition.language_to,
                                          report->automatic_candidates,
                                          report->automatic_breaks,
                                          report->unavailable_language_spans,
                                          report->expanded_fragments,
                                          report->tracked_pairs,
                                          report->optical_edges,
                                          report->overfull_lines,
                                          report->line_usage_count,
                                          report->total_shaper_calls,
                                          report->outline_calls,
                                          report->provider_calls};
    for (size_t i = 0; i < sizeof(language_fields) / sizeof(*language_fields); ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_LANGUAGE_PRESENT + i) * 8, 8, language_fields[i]);
    }
    for (size_t i = 0; i < 10; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_CPU_US_0 + i) * 8, 8, report->cpu_us[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_COMMAND_CPU_US * 8, 8, report->command_cpu_us);
    for (size_t i = 0; i < 22; ++i)
    {
        encode(header + 4 + (LITRYN_APP_FIELD_FITTING_INDEX_CLUSTERS + i) * 8, 8,
               report->search_details[i]);
    }
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_PACKET_BYTES * 8, 8, report->packet_bytes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_SVG_BYTES * 8, 8, report->svg_bytes);
    encode(header + 4 + (size_t)LITRYN_APP_FIELD_TOTAL_OVERFLOW * 8, 8, report->total_overflow);
    unsigned char line_bytes[LITRYN_COMPOSITION_DIAGNOSTIC_LINES * LITRYN_APP_RECORD_LINE];
    if (report->line_usage_count > LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
    {
        return false;
    }
    for (size_t i = 0; i < report->line_usage_count; ++i)
    {
        const litryn_composition_line_usage *line = &report->line_usage[i];
        const litryn_u64 line_words[] = {line->line,
                                         line->page,
                                         (litryn_u64)line->body,
                                         (litryn_u64)line->target,
                                         (litryn_u64)line->logical,
                                         (litryn_u64)line->optical,
                                         (litryn_u64)line->residual,
                                         (litryn_u64)line->origin,
                                         (litryn_u64)line->left,
                                         (litryn_u64)line->right,
                                         line->flags};
        for (size_t j = 0; j < 11; ++j)
        {
            encode(line_bytes + i * LITRYN_APP_RECORD_LINE + j * 8, 8, line_words[j]);
        }
    }
    /* A field only some operations carry (protocol/editor_app.json `carriers`): in no other's
     * response, and in every answered one of those that always carry it. */
    for (unsigned field = 0; field < LITRYN_APP_RESPONSE_WORDS; ++field)
    {
        const bool given = be64(header + 4 + (size_t)field * 8) != 0;
        if ((given && !litryn_app_field_carried(field, (unsigned)operation, result == LITRYN_OK)) ||
            (!given && result == LITRYN_OK &&
             litryn_app_field_required(field, (unsigned)operation)))
        {
            return false;
        }
    }
    const bool sent = write(user, header, sizeof(header)) && write(user, source, source_length) &&
                      write(user, text, text_length) &&
                      write_atoms(s, atoms_start, atoms_sent, write, user) &&
                      (wired       ? wire_write(transport, &sections, write, user)
                       : segmented ? sections_stream(&sections, write, user)
                       : pieced    ? pieces_stream(&complete, write, user)
                                   : write(user, snapshot.html, snapshot.html_length)) &&
                      (!diagnostic || write(user, report->document.diagnostic, diagnostic)) &&
                      write_problems(s, report, problem_count, problems, write, user) &&
                      write(user, composition.language.text, composition.language.length) &&
                      write(user, line_bytes, report->line_usage_count * LITRYN_APP_RECORD_LINE) &&
                      (!graph || write_publishing(graph, view, write, user)) &&
                      write(user, clipboard, clipboard_length) &&
                      (!resource || (write(user, resource->digest, sizeof(resource->digest)) &&
                                     write(user, resource->bytes, resource->length))) &&
                      (!facts || write(user, facts->data, facts_length + json_length)) &&
                      preflight_write(preflight, preflight_bytes, preflight_length, write, user) &&
                      (!proof || write(user, proof->data, proof_length));
    /* The host now holds exactly these sections. An empty record sends the next one whole. */
    if (transport)
    {
        wire_free(transport);
    }
    if (sent && transport && sections.count)
    {
        section_hold(transport, &sections);
    }
    /* The host now holds this source and projection, whole: the next response replaces them. */
    if (sent && sources && sources->replaces)
    {
        sources->held =
            hold_copy(sources->allocator, &sources->source, &sources->source_capacity, whole,
                      whole_length) &&
            hold_copy(sources->allocator, &sources->projection, &sources->projection_capacity,
                      projection.text, projection.text_bytes) &&
            hold_atoms(sources, s);
        sources->source_length = sources->held ? whole_length : 0;
        sources->projection_length = sources->held ? projection.text_bytes : 0;
        sources->units = sources->held ? projection.utf16_length : 0;
        sources->atom_count = sources->held ? sources->atom_count : 0;
    }
    return sent;
}

bool litryn_editor_write_sections_response(
    litryn_editor_session *session, litryn_u64 operation, litryn_u64 document, litryn_result result,
    const litryn_editor_receipt *receipt, const litryn_live_report *report, bool paint,
    size_t live_bytes, size_t peak_bytes, const void *clipboard, size_t clipboard_length,
    const litryn_live_resource *resource, const litryn_vector *facts,
    const litryn_native_preflight *preflight, const litryn_vector *proof,
    litryn_editor_section_transport *transport, litryn_editor_source_transport *sources,
    litryn_editor_write_fn write, void *user)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    const bool query = operation == LITRYN_APP_OP_PUBLISHING_STATE && result == LITRYN_OK;
    if (query)
    {
        result = litryn_editor_session_publishing(
            session, litryn_editor_session_state(session).revision, &graph);
        if (result == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY)
        {
            result = litryn_publishing_get(graph.result, &view);
        }
    }
    /* The composition state holds its language's tag, however long, until it is written. */
    litryn_editor_composition_state composition = {0};
    const bool composed = operation == LITRYN_APP_OP_COMPOSITION_STATE && result == LITRYN_OK;
    if (composed)
    {
        result = litryn_editor_session_composition(
            session, litryn_editor_session_state(session).revision, &composition);
    }
    const bool sections =
        transport && paint &&
        (operation == LITRYN_APP_OP_PREPARE_SECTIONS || operation == LITRYN_APP_OP_COMPLETE);
    const bool sent =
        write_response(session, operation, document, result, receipt, report, paint, live_bytes,
                       peak_bytes, clipboard, clipboard_length, resource, facts, preflight, proof,
                       query && result == LITRYN_OK ? &graph : NULL, &view,
                       composed && result == LITRYN_OK ? &composition : NULL,
                       sections ? transport : NULL, sources, write, user);
    litryn_editor_composition_state_destroy(&composition);
    litryn_publishing_report_destroy(&graph);
    return sent;
}
