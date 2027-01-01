/* What a built scene says of itself: facts, explanation, preflight, PDF/X, fonts and images
 * used. */
#include "glyph_geometry.h"
#include "icc.h"
#include "native_publication.h"
#include "native_scene_internal.h"
#include <string.h>

/* Page and flattened tree position: the whole paint order of an object. A declared row of a
 * flow body has no page (SIZE_MAX); its copies paint. */
static void object_key(const litryn_publishing_view *model, size_t i, size_t *page, unsigned *paint)
{
    if (i < model->graphic_count)
    {
        *page = model->graphics[i].page;
        *paint = model->graphics[i].paint;
        return;
    }
    i -= model->graphic_count;
    *page = model->images[i].page;
    *paint = model->images[i].paint;
}

/* Explicit canonical fields, never native struct bytes or pointer identities. */
typedef struct facts_writer
{
    litryn_vector bytes;
    size_t cap;
    /* The document's spot inks, which the facts name by their places (facts_ink). */
    const litryn_spot_ink *spots;
    size_t spot_count;
} facts_writer;

static litryn_result facts_bytes(facts_writer *w, const void *bytes, size_t length)
{
    if (length > w->cap - w->bytes.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (w->bytes.data && length)
    {
        memcpy((unsigned char *)w->bytes.data + w->bytes.length, bytes, length);
    }
    w->bytes.length += length;
    return LITRYN_OK;
}

static litryn_result facts_words(facts_writer *w, const litryn_u64 *words, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        unsigned char bytes[8];
        for (unsigned j = 0; j < 8; ++j)
        {
            bytes[j] = (unsigned char)(words[i] >> (8 * j));
        }
        TRY(facts_bytes(w, bytes, sizeof(bytes)));
    }
    return LITRYN_OK;
}

#define FACTS(...) \
    do \
    { \
        const litryn_u64 values_[] = {__VA_ARGS__}; \
        TRY(facts_words(w, values_, sizeof(values_) / sizeof(values_[0]))); \
    } while (0)

static litryn_result facts_name(facts_writer *w, const char *name)
{
    const size_t length = strlen(name);
    FACTS(length);
    return facts_bytes(w, name, length);
}

/* Story `story`'s id (litryn_publishing_story_id). */
static litryn_result facts_story_name(facts_writer *w, const litryn_publishing_view *model,
                                      size_t story)
{
    litryn_spelling id;
    litryn_spelling_init(&id, w->bytes.allocator);
    litryn_result r = litryn_publishing_story_id(model->order, story, &id);
    r = r == LITRYN_OK ? facts_name(w, id.bytes) : r;
    litryn_spelling_destroy(&id);
    return r;
}

static litryn_result facts_length(facts_writer *w, litryn_quantity_length length)
{
    FACTS(length.absolute.numerator, length.absolute.denominator, length.absolute.negative,
          length.em.numerator, length.em.denominator, length.em.negative);
    return LITRYN_OK;
}

/* An ink exactly (LANGUAGE §5): its space, flags, spot ink's place and four channels. */
static litryn_result facts_ink(facts_writer *w, const litryn_ink *ink)
{
    size_t place = 0;
    if (ink->space == LITRYN_INK_SPOT)
    {
        place = litryn_spot_find(w->spots, w->spot_count, ink->spot);
        if (place == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(facts_name(w, "<ink>"));
    FACTS(ink->space, ink->flags, place, ink->value[0], ink->value[1], ink->value[2],
          ink->value[3]);
    return LITRYN_OK;
}

/* A text's display, its pages and frames the publication's: `stand` says where the text stands. */
static litryn_result facts_display(facts_writer *w, const litryn_text_display_view *v,
                                   const litryn_text_stand *stand)
{
    FACTS(v->line_count, v->cluster_count, v->draw_count, v->display_length, v->overset);
    if (v->display_length > w->cap - w->bytes.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (w->bytes.data)
    {
        TRY(litryn_text_display_copy_text(v, (unsigned char *)w->bytes.data + w->bytes.length));
    }
    w->bytes.length += v->display_length;
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, i);
        const litryn_line_box b = litryn_text_display_line_box(v, i);
        FACTS(litryn_native_line_frame(v, stand, i), l.composition_line,
              litryn_text_stand_page(stand, (litryn_text_page){l.page}), l.paragraph,
              l.logical_start, l.logical_length, (litryn_u64)l.block_start, (litryn_u64)l.baseline,
              (litryn_u64)l.block_end, (litryn_u64)l.logical_inline_advance,
              (litryn_u64)l.optical_inline_advance, (litryn_u64)l.inline_origin,
              (litryn_u64)l.left_protrusion, (litryn_u64)l.right_protrusion, l.first_cluster,
              l.cluster_count, l.first_glyph, l.glyph_count, (litryn_u64)b.left, (litryn_u64)b.top,
              (litryn_u64)b.right, (litryn_u64)b.bottom,
              litryn_text_stand_page(stand, (litryn_text_page){b.page}), b.order);
        /* Which amounts set its hangs (TEXT_COMPOSITION "Optical margin alignment") only where
         * the face's own data or a `protrusion-amounts` table set one, so facts without them
         * stay. */
        if (l.left_source >= LITRYN_MARGIN_PROTRUSION_FONT ||
            l.right_source >= LITRYN_MARGIN_PROTRUSION_FONT)
        {
            FACTS(l.left_source, l.right_source);
        }
    }
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, 0);
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_text_display_cluster c = litryn_text_display_read_cluster(&records, i);
        const litryn_glyph_geometry_cluster *g = &c.geometry;
        FACTS(litryn_text_stand_page(stand, (litryn_text_page){g->page}), g->line,
              g->visual_ordinal, (litryn_u64)g->inline_start, (litryn_u64)g->shape_advance,
              (litryn_u64)g->word_space_delta, (litryn_u64)g->tracking_delta,
              (litryn_u64)g->fixed_tracking, (litryn_u64)g->inline_end, g->suppressed,
              g->display_empty, g->first_glyph, g->glyph_count, c.logical_start, c.logical_length,
              c.level, c.direction);
        /* Desired spacing (LANGUAGE §6) only where some is set, so facts without it stay. */
        if (g->desired_word_space || g->desired_letter_spacing)
        {
            FACTS((litryn_u64)g->desired_word_space, (litryn_u64)g->desired_letter_spacing);
        }
        /* Maths' spaces in a justified line (LANGUAGE "Maths") likewise. */
        if (g->math_glue_delta)
        {
            FACTS((litryn_u64)g->math_glue_delta);
        }
    }
    records = litryn_text_display_read_records(v, 0);
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_draw d = litryn_text_display_read_draw(&records, i);
        const litryn_text_draw_style *style = litryn_text_display_read_style(&records, &d);
        const litryn_glyph_geometry_glyph *g = &d.geometry;
        FACTS(litryn_text_stand_page(stand, (litryn_text_page){g->page}), g->line, g->cluster,
              g->glyph, g->face.value, (litryn_u64)g->inline_origin, (litryn_u64)g->block_origin,
              (litryn_u64)g->inline_advance, (litryn_u64)g->block_advance,
              g->horizontal_scale_numerator, g->horizontal_scale_denominator,
              (litryn_u64)(*style).materialized_size, (*style).units_per_em);
        TRY(facts_length(w, (*style).size));
        if (style->ink.space)
        {
            TRY(facts_ink(w, &style->ink));
        }
        /* A turned glyph, only where turned: its inline axis, and its
         * block axis's shear where it has one. */
        if (litryn_text_draw_style_turned(style))
        {
            int64_t shear[2];
            litryn_text_draw_style_shear(style, shear);
            FACTS((litryn_u64)style->axes[0], (litryn_u64)style->axes[1]);
            if (shear[0] || shear[1])
            {
                FACTS((litryn_u64)shear[0], (litryn_u64)shear[1]);
            }
        }
        /* A leaning glyph (LANGUAGE §6), only where it leans. */
        if (style->lean[0] || style->lean[1])
        {
            FACTS((litryn_u64)style->lean[0], (litryn_u64)style->lean[1]);
        }
    }
    return LITRYN_OK;
}

static litryn_result facts_path(facts_writer *w, const litryn_path_segment *path, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        FACTS(path[i].verb, (litryn_u64)path[i].x[0], (litryn_u64)path[i].y[0],
              (litryn_u64)path[i].x[1], (litryn_u64)path[i].y[1], (litryn_u64)path[i].x[2],
              (litryn_u64)path[i].y[2]);
    }
    return LITRYN_OK;
}

/* A story set on a non-printing layer: every line it placed is in a non-printing frame. A story
 * is printing or not as a whole (one read partly in output is refused by the graph). */
static bool facts_hidden(const litryn_publishing_view *model, const litryn_text_display_view *v,
                         const litryn_text_stand *stand)
{
    for (size_t k = 0; k < v->line_count; ++k)
    {
        if (!litryn_publishing_frame_at(model->order, litryn_native_line_frame(v, stand, k))
                 .non_printing)
        {
            return false;
        }
    }
    return v->line_count != 0;
}

/* facts_emit's scopes, masks and paint, in stream order, `renumbered` room for `most` masks. */
static litryn_result facts_graphics(const litryn_native_scene *s,
                                    const litryn_publishing_view *model, facts_writer *w,
                                    unsigned *renumbered, size_t most)
{
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    unsigned seen = 0;
    unsigned written = 0;
    size_t on = SIZE_MAX;
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page != on)
        {
            on = g->page;
            seen = written = 0;
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(seen < most);
            renumbered[seen++] = g->omitted ? 0 : ++written;
        }
        if (g->omitted)
        {
            continue;
        }
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            /* A scope is a composition fact: which, in what stream position, with what effects.
             * Everything an output could draw differently is here, in exact fixed values. */
            TRY(facts_name(w, g->op == LITRYN_TEXT_SVG_OPEN        ? "<scope>"
                              : g->op == LITRYN_TEXT_SVG_CLOSE     ? "</scope>"
                              : g->op == LITRYN_TEXT_SVG_MASK_OPEN ? "<mask>"
                                                                   : "</mask>"));
            FACTS(g->page, g->before_line);
            if (g->op == LITRYN_TEXT_SVG_OPEN)
            {
                const litryn_text_svg_scope *o = &g->scope;
                FACTS((litryn_u64)o->matrix.a, (litryn_u64)o->matrix.b, (litryn_u64)o->matrix.c,
                      (litryn_u64)o->matrix.d, (litryn_u64)o->matrix.e, (litryn_u64)o->matrix.f,
                      o->clipped, o->clip_count,
                      o->mask && o->mask <= seen ? renumbered[o->mask - 1] : 0u,
                      (litryn_u64)o->opacity);
                if (o->blend || o->isolated)
                {
                    FACTS(UINT64_C(0x626c656e64), o->blend, o->isolated); /* "blend" */
                }
                if (o->clip_even_odd)
                {
                    FACTS(UINT64_C(0x6576656e6f6464)); /* "evenodd" */
                }
                TRY(facts_path(w, o->clip, o->clip_count));
            }
            continue;
        }
        /* A story-anchored figure has no object in the tree: no name and no rank. Its identity
         * here is the page and line it paints before, and its digest. A record's source only
         * means a row on a paint. */
        const bool figure = g->source >= model->graphic_count + model->image_count;
        size_t page = g->page;
        unsigned rank = 0;
        if (!figure)
        {
            object_key(model, g->source, &page, &rank);
        }
        /* Its rank is its identity. */
        TRY(facts_name(w, ""));
        FACTS(g->page, g->before_line, rank, g->line, (litryn_u64)g->left, (litryn_u64)g->top,
              (litryn_u64)g->right, (litryn_u64)g->bottom, (litryn_u64)g->stroke, g->rgb[0],
              g->rgb[1], g->rgb[2], g->image.encoded != NULL);
        if (g->path)
        {
            FACTS(g->path_count);
            TRY(facts_path(w, g->path, g->path_count));
        }
        if (g->outline_count)
        {
            /* An ellipse's or a stroked rectangle's own outline, and whether it is stroked. */
            FACTS(g->outline_count, g->outlined);
            TRY(facts_path(w, g->outline, g->outline_count));
        }
        if (g->head)
        {
            TRY(facts_name(w, "<head>")); /* An arrowhead, after its stroke. */
        }
        if (g->ink.space || g->overprint)
        {
            /* What its paint prints as, and whether it overprints (LANGUAGE §5). */
            TRY(facts_ink(w, &g->ink));
            FACTS(g->overprint);
        }
        for (size_t k = 0; k < g->gradient.count; ++k)
        {
            if (g->gradient.stops[k].ink.space)
            {
                FACTS(k);
                TRY(facts_ink(w, &g->gradient.stops[k].ink));
            }
        }
        if (g->even_odd || g->miter || g->gradient.placed)
        {
            /* A placed SVG's: an even-odd fill, a miter limit, a gradient's own geometry. */
            TRY(facts_name(w, "<svg>"));
            FACTS(g->even_odd, (litryn_u64)g->miter, g->gradient.placed,
                  (litryn_u64)g->gradient.geometry[0], (litryn_u64)g->gradient.geometry[1],
                  (litryn_u64)g->gradient.geometry[2], (litryn_u64)g->gradient.geometry[3]);
            if (g->gradient.radial &&
                (g->gradient.geometry[4] || g->gradient.geometry[5] != g->gradient.geometry[2]))
            {
                /* An elliptic radial one's second radius (a circle's is its first, turned). */
                FACTS((litryn_u64)g->gradient.geometry[4], (litryn_u64)g->gradient.geometry[5]);
            }
        }
        if (g->cap || g->join || g->align || g->dash_count)
        {
            /* A stroke's line other than butt, mitred, centred and solid (LANGUAGE §5). */
            TRY(facts_name(w, "<line>"));
            FACTS(g->cap, g->join, g->align, g->dash_count);
            for (size_t k = 0; k < g->dash_count; ++k)
            {
                FACTS((litryn_u64)g->dash[k]);
            }
        }
        if (g->image.encoded)
        {
            TRY(facts_bytes(w, g->image.digest, 32));
            /* A placed page: which, and the name its preview box shows. */
            FACTS(g->image.format, g->image.pdf_page, g->image.pdf_box, strlen(g->image.name));
            TRY(facts_bytes(w, (const unsigned char *)g->image.name, strlen(g->image.name)));
            for (size_t j = 0; j < 4; ++j)
            {
                FACTS((litryn_u64)g->image.clip[j], (litryn_u64)g->image.image[j]);
            }
            if (g->image.interpolate)
            {
                TRY(facts_name(w, "<effect>")); /* A shadow's or a glow's pixels. */
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result facts_emit(const litryn_native_scene *s, const litryn_publishing_view *model,
                                facts_writer *w)
{
    const child *children = s->children.data;
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(s->inspection, &inspection, &work));
    /* A document with no story composed no text and so used no face. */
    const litryn_text_display_view *first = model->story_count ? &children[0].display : NULL;
    const size_t faces = first ? litryn_font_resources_count(first->resources) : 0;
    /* Output's paint: a record on a non-printing layer is not part of it (LANGUAGE §12). */
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t kept = 0;
    for (size_t i = 0; i < s->graphics.length; ++i)
    {
        kept += !graphics[i].omitted;
    }
    /* Nor is its text: a non-printing story's facts are an empty display, and its lines none. */
    const litryn_native_scene_run *runs = s->runs.data;
    size_t kept_lines = 0;
    for (size_t i = 0; i < s->runs.length; ++i)
    {
        kept_lines += runs[i].non_printing ? 0 : runs[i].count;
    }
    TRY(facts_bytes(w, "LTF1LE\0\0", 8));
    FACTS(model->page_count, model->story_count, model->frame_count, kept, kept_lines, faces);
    /* Print colour (LANGUAGE §5): the spot inks and the CMYK profile's bytes, when any. */
    for (size_t i = 0; i < w->spot_count; ++i)
    {
        TRY(facts_name(w, "<spot>"));
        TRY(facts_name(w, w->spots[i].name));
        FACTS(w->spots[i].fallback[0], w->spots[i].fallback[1], w->spots[i].fallback[2],
              w->spots[i].fallback[3]);
    }
    if (s->cmyk_profile.length)
    {
        TRY(facts_name(w, "<cmyk-profile>"));
        FACTS(s->cmyk_profile.length);
        TRY(facts_bytes(w, s->cmyk_profile.data, s->cmyk_profile.length));
    }
    for (size_t i = 0; i < faces; ++i)
    {
        litryn_font_resource resource;
        TRY(litryn_font_resources_get(first->resources, first->resource_namespace, i + 1,
                                      &resource));
        FACTS(resource.length, resource.face_index, resource.units_per_em, resource.glyph_count);
        TRY(facts_bytes(w, resource.bytes, resource.length));
    }
    for (size_t i = 0; i < model->page_count; ++i)
    {
        const litryn_publishing_page_view p_place = litryn_publishing_page_at(model->order, i);
        const litryn_publishing_page *p = p_place.definition;
        const litryn_page_box *b = &inspection.page_boxes[i];
        TRY(facts_name(w, p_place.id));
        TRY(facts_length(w, p->paper->width));
        TRY(facts_length(w, p->paper->height));
        /* Its bleed by edge, and its slug when it has one. */
        bool uniform =
            !p->paper->slug[0].absolute.numerator && !p->paper->slug[1].absolute.numerator &&
            !p->paper->slug[2].absolute.numerator && !p->paper->slug[3].absolute.numerator;
        for (size_t k = 1; k < 4; ++k)
        {
            const litryn_quantity_rational *edge = &p->paper->bleed[k].absolute;
            const litryn_quantity_rational *top = &p->paper->bleed[0].absolute;
            uniform = uniform && edge->numerator == top->numerator &&
                      edge->denominator == top->denominator && edge->negative == top->negative &&
                      !p->paper->bleed[k].em.numerator;
        }
        TRY(facts_length(w, p->paper->bleed[0]));
        for (size_t k = 1; !uniform && k < 4; ++k)
        {
            TRY(facts_length(w, p->paper->bleed[k]));
        }
        for (size_t k = 0; !uniform && k < 4; ++k)
        {
            TRY(facts_length(w, p->paper->slug[k]));
        }
        FACTS((litryn_u64)b->paper_width, (litryn_u64)b->paper_height, (litryn_u64)b->body_left,
              (litryn_u64)b->body_top, (litryn_u64)b->body_right, (litryn_u64)b->body_bottom,
              (litryn_u64)b->consumed_flow_extent, b->source_page, b->blank, b->overfull);
    }
    for (size_t i = 0; i < model->frame_count; ++i)
    {
        const litryn_publishing_frame_view f_position = litryn_publishing_frame_at(model->order, i);
        const litryn_publishing_frame *f = f_position.definition;
        const size_t copy = f_position.story - model->single_story_count;
        TRY(f->instance ? facts_story_name(w, model, f_position.story)
                        : facts_name(w, f_position.id));
        FACTS(f_position.page, f_position.story,
              f_position.next == SIZE_MAX ? UINT64_MAX : f_position.next,
              f->instance ? copy + 1 : 0, f->columns, f_position.paint);
        for (size_t j = 0; j < LITRYN_PUBLISHING_FRAME_LENGTHS; ++j)
        {
            TRY(facts_length(w, f->lengths[j]));
        }
    }
    for (size_t i = 0; i < model->story_count; ++i)
    {
        const size_t first_frame = litryn_publishing_story_at(model->order, i).first_frame;
        TRY(facts_story_name(w, model, i));
        FACTS(i < model->single_story_count ? 0 : i - model->single_story_count + 1,
              first_frame == SIZE_MAX ? UINT64_MAX : first_frame);
        if (facts_hidden(model, &children[i].display, children[i].stand))
        {
            FACTS(0, 0, 0, 0, children[i].display.overset);
            continue;
        }
        TRY(facts_display(w, &children[i].display, children[i].stand));
    }
    for (size_t i = 0; i < s->runs.length; ++i)
    {
        for (size_t k = 0; !runs[i].non_printing && k < runs[i].count; ++k)
        {
            FACTS(runs[i].owner.story, runs[i].owner.local + k);
        }
    }
    /* A mask's ordinal counts its page's output definitions: a table of a page's masks. */
    size_t most = 0;
    for (size_t i = 0, held = 0; i < s->graphics.length; ++i)
    {
        held = i && graphics[i].page == graphics[i - 1].page ? held : 0;
        held += graphics[i].op == LITRYN_TEXT_SVG_MASK_OPEN;
        most = held > most ? held : most;
    }
    litryn_vector table;
    TRY(litryn_vector_init(&table, w->bytes.allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result tabled = litryn_vector_reserve(&table, most);
    tabled = tabled == LITRYN_OK ? facts_graphics(s, model, w, table.data, most) : tabled;
    litryn_vector_destroy(&table);
    TRY(tabled);
    /* A table's rows painted again after its breaks (LANGUAGE §8): which lines, where. */
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const litryn_native_presentation *owner = children[i].owner;
        const litryn_native_table_repeat *r = owner ? owner->table_repeats.data : NULL;
        for (size_t k = 0; r && k < owner->table_repeats.length; ++k)
        {
            TRY(facts_name(w, "<repeat>"));
            FACTS(i, r[k].line, r[k].anchor, litryn_text_stand_page(children[i].stand, r[k].page),
                  (litryn_u64)r[k].inline_offset, (litryn_u64)r[k].block_offset, r[k].after);
        }
    }
    return LITRYN_OK;
}

#undef FACTS

static litryn_result scene_model(const litryn_native_scene *s, const litryn_source *source,
                                 const litryn_authored_result *authored,
                                 const litryn_publishing *publishing, litryn_publishing_view *out)
{
    REQUIRE(s && source && authored && publishing && out);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    REQUIRE(model.source_id.value == s->identity.source && model.revision == s->identity.revision &&
            model.story_count == s->children.length);
    const child *children = s->children.data;
    for (size_t i = 0; i < model.story_count; ++i)
    {
        child checked;
        /* A repeated text's copy on a pending page is not composed: there is nothing to bind. */
        TRY(children[i].owner->frame
                ? litryn_native_scene_child_check(
                      source, authored, publishing, &model, i, s->identity.frame, children[i].owner,
                      children[i].stand, children[i].retained, scene_asked(s), &checked)
                : LITRYN_OK);
    }
    *out = model;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_preflight(const litryn_native_scene *s,
                                            const litryn_source *source,
                                            const litryn_authored_result *authored,
                                            const litryn_publishing *publishing,
                                            litryn_native_preflight *out)
{
    REQUIRE(out);
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    litryn_native_preflight report = {
        .pages = model.page_count, .stories = model.story_count, .allocator = s->caller};
    if (model.story_count > SIZE_MAX / sizeof(unsigned))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (model.story_count)
    {
        TRY(litryn_allocate(s->caller, model.story_count * sizeof(unsigned), _Alignof(unsigned),
                            (void **)&report.flags));
    }
    const child *children = s->children.data;
    for (size_t i = 0; i < model.story_count; ++i)
    {
        unsigned flags = 0;
        if (litryn_publishing_story_at(model.order, i).first_frame == SIZE_MAX)
        {
            flags |= LITRYN_NATIVE_PROOF_UNPLACED;
        }
        if (children[i].owner->layout.overset)
        {
            flags |= LITRYN_NATIVE_PROOF_OVERSET;
        }
        if (i == 0 && s->problem)
        {
            flags |= LITRYN_NATIVE_PROOF_PROBLEM;
        }
        report.flags[i] = flags;
        report.blocked += flags != 0;
    }
    *out = report;
    return LITRYN_OK;
}

litryn_result litryn_native_preflight_add(litryn_native_preflight *report,
                                          const litryn_native_scene *s)
{
    REQUIRE(report && s && s->children.length == report->stories);
    const child *children = s->children.data;
    for (size_t i = 0; i < report->stories; ++i)
    {
        if (children[i].owner->layout.overset)
        {
            report->blocked += !report->flags[i];
            report->flags[i] |= LITRYN_NATIVE_PROOF_OVERSET;
        }
    }
    return LITRYN_OK;
}

void litryn_native_preflight_release(litryn_native_preflight *report)
{
    if (report && report->flags)
    {
        litryn_deallocate(report->allocator, report->flags, report->stories * sizeof(unsigned),
                          _Alignof(unsigned));
    }
    if (report)
    {
        report->flags = NULL;
    }
}

void litryn_native_scene_problem(litryn_native_scene *s, bool stands)
{
    s->problem = stands;
}

litryn_result litryn_native_scene_explain(const litryn_native_scene *s, const litryn_source *source,
                                          const litryn_authored_result *authored,
                                          const litryn_publishing *publishing,
                                          unsigned flow_outcome, size_t flow_failed,
                                          litryn_vector *out)
{
    REQUIRE(s && source && authored && publishing && out);
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    const child *children = s->children.data;
    for (size_t story = 0; story < s->children.length; ++story)
    {
        const child *c = &children[story];
        litryn_native_placements placed;
        TRY(litryn_native_placements_get(c->owner, &placed));
        const size_t count = placed.count;
        const litryn_text_display_view *d = &c->display;
        size_t last_paragraph = SIZE_MAX;
        size_t last_frame = SIZE_MAX;
        /* In reading order, a pending page's lines too, which their range alone places. */
        for (size_t i = 0; d->framed && count && i < d->placed_count; ++i)
        {
            const litryn_glyph_placed_range *r =
                &d->placed[d->placed_order ? d->placed_order[i] : i];
            const size_t frame = litryn_text_stand_frame(c->stand, (litryn_text_frame){r->frame});
            for (size_t line = r->line; line < r->line + r->count; ++line)
            {
                const size_t paragraph = litryn_text_display_page_paragraph(d, r->page, line);
                REQUIRE(paragraph < count && frame < model.frame_count);
                const litryn_native_placement at = litryn_native_placement_at(&placed, paragraph);
                const litryn_native_placement *p = &at;
                const bool first = paragraph != last_paragraph;
                litryn_native_explanation e = {
                    .story = story,
                    .paragraph = paragraph,
                    .line = line,
                    .page = litryn_publishing_frame_at(model.order, frame).page,
                    .source = p->source,
                    .length = p->length};
                bool add = false;
                if (first && p->composed.reason)
                {
                    const litryn_native_placement caused =
                        p->composed.cause < count
                            ? litryn_native_placement_at(&placed, p->composed.cause)
                            : at;
                    const litryn_native_placement *cause = &caused;
                    e.kind = LITRYN_NATIVE_EXPLAIN_KEEP;
                    e.reason = p->composed.reason;
                    e.cause_source = cause->source;
                    e.cause_length = cause->length;
                    e.minimum = p->composed.reason == 4   ? 0
                                : p->composed.reason == 3 ? cause->keep.minimum_after
                                                          : cause->keep.minimum_before;
                    add = true;
                }
                else if (first && p->transition)
                {
                    e.kind = LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE;
                    e.reason = p->transition;
                    add = true;
                }
                else if (last_frame != SIZE_MAX && frame != last_frame)
                {
                    e.kind = LITRYN_NATIVE_EXPLAIN_REGION_FULL;
                    add = true;
                }
                if (add && !p->generated)
                {
                    TRY(litryn_vector_append(out, &e, 1));
                }
                last_paragraph = paragraph;
                last_frame = frame;
            }
        }
        if (c->owner->layout.overset)
        {
            /* The first unplaced paragraph, or the last placed one when it split. */
            size_t paragraph = last_paragraph == SIZE_MAX ? 0 : last_paragraph;
            if (last_paragraph != SIZE_MAX && paragraph + 1 < count)
            {
                ++paragraph;
            }
            const litryn_authored_origin whole =
                litryn_publishing_story_at(model.order, story).definition->whole;
            size_t flow = SIZE_MAX;
            for (size_t f = 0; f < model.sequence_count; ++f)
            {
                flow = model.sequences[f].story == story ? f : flow;
            }
            const unsigned reason =
                flow != SIZE_MAX && flow == flow_failed && flow_outcome == LITRYN_NATIVE_FLOW_LIMIT
                    ? LITRYN_NATIVE_OVERSET_FLOW_LIMIT
                    : LITRYN_NATIVE_OVERSET_RAN_OUT;
            const litryn_native_explanation e = {
                .kind = LITRYN_NATIVE_EXPLAIN_OVERSET,
                .reason = reason,
                .story = story,
                .paragraph = paragraph,
                .line = SIZE_MAX,
                .page = SIZE_MAX,
                .source =
                    count ? litryn_native_placement_at(&placed, paragraph).source : whole.start,
                .length =
                    count ? litryn_native_placement_at(&placed, paragraph).length : whole.length};
            TRY(litryn_vector_append(out, &e, 1));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_facts(const litryn_native_scene *s, const litryn_source *source,
                                        const litryn_authored_result *authored,
                                        const litryn_publishing *publishing,
                                        litryn_allocator allocator, size_t cap, litryn_vector *out)
{
    REQUIRE(s && source && authored && publishing && out && cap &&
            litryn_allocator_is_valid(allocator));
    if (litryn_native_scene_stopped(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view model;
    TRY(scene_model(s, source, authored, publishing, &model));
    facts_writer w = {.cap = cap, .spots = s->spots.data, .spot_count = s->spots.length};
    TRY(litryn_vector_init(&w.bytes, allocator, 1, 1));
    /* Count before one bounded vector reservation; neither pass changes any input owner. */
    litryn_result status = facts_emit(s, &model, &w);
    const size_t length = w.bytes.length;
    w.bytes.length = 0;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&w.bytes, length);
    }
    if (status == LITRYN_OK)
    {
        status = facts_emit(s, &model, &w);
    }
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return status;
    }
    *out = w.bytes;
    return LITRYN_OK;
}

/* The resolution a picture's pixels print at along one of its axes: `pixels` over the axis's
 * length on the page, the image's own `length` mapped by the linear part of `map` (Q31.32), in
 * pixels per inch, rounded down. The quotient is formed in binary64 from the exact integers, so
 * the same scene gives the same number everywhere; zero for an axis mapped to nothing. */
static uint32_t axis_ppi(const litryn_affine *map, bool horizontal, uint64_t length,
                         uint32_t pixels)
{
    const double one = (double)LITRYN_AFFINE_ONE;
    const double x = (double)(horizontal ? map->a : map->c) / one * (double)length / one;
    const double y = (double)(horizontal ? map->b : map->d) / one * (double)length / one;
    const double squared = x * x + y * y; /* Inches, squared. */
    if (!(squared > 0))
    {
        return 0;
    }
    /* The largest p with p * p * squared <= pixels * pixels. */
    const double target = (double)pixels * (double)pixels;
    uint64_t low = 0;
    uint64_t high = UINT32_MAX;
    while (low < high)
    {
        const uint64_t mid = low + (high - low + 1) / 2;
        if ((double)mid * (double)mid * squared <= target)
        {
            low = mid;
        }
        else
        {
            high = mid - 1;
        }
    }
    return (uint32_t)low;
}

void litryn_native_image_resolution(const litryn_affine *map, const litryn_layout_unit rect[4],
                                    const uint32_t pixels[2], uint32_t ppi[2])
{
    ppi[0] = axis_ppi(map, true, (uint64_t)rect[2] - (uint64_t)rect[0], pixels[0]);
    ppi[1] = axis_ppi(map, false, (uint64_t)rect[3] - (uint64_t)rect[1], pixels[1]);
}

static litryn_result output_problem(litryn_native_output_check *c, litryn_publishing_hint hint,
                                    litryn_authored_origin origin)
{
    const litryn_native_output_problem problem = {hint, origin};
    return litryn_vector_append(&c->problems, &problem, 1);
}

/* An ICC profile of version 4.3 or 4.4 (icc.h), written with a warning at its place. */
static litryn_result pdfx_warn(litryn_native_output_check *c, uint32_t version,
                               litryn_authored_origin origin)
{
    if (!litryn_icc_version_pdfx_newer(version))
    {
        return LITRYN_OK;
    }
    const litryn_native_pdfx_warning warning = {
        {LITRYN_PUBLISHING_WARNING_PDFX_ICC_VERSION, origin}, version};
    return litryn_vector_append(&c->warnings, &warning, 1);
}

/* An origin written, or none (zero length: absent). */
static litryn_authored_origin pdfx_written(litryn_authored_origin origin)
{
    return origin.length ? origin : (litryn_authored_origin){.start = SIZE_MAX};
}

/* Record i's file: at the page tree's \image that is this record, else at the first naming it. */
static litryn_authored_origin pdfx_image_at(const litryn_publishing_view *view,
                                            const litryn_text_svg_graphic *record)
{
    litryn_authored_origin at = {.start = SIZE_MAX};
    const size_t own = record->source - view->graphic_count;
    if (record->source >= view->graphic_count && own < view->image_count &&
        !memcmp(view->resources[view->images[own].resource].digest, record->image.digest, 32))
    {
        at = view->images[own].file;
    }
    for (size_t k = 0; k < view->image_count && at.start == SIZE_MAX; ++k)
    {
        if (!memcmp(view->resources[view->images[k].resource].digest, record->image.digest, 32))
        {
            at = view->images[k].file;
        }
    }
    return at;
}

/* A picture as X-4 judges it: its file and, for a PDF, its page and box. */
typedef struct pdfx_picture
{
    unsigned char digest[32];
    size_t format, page, box;
} pdfx_picture;

/* Whether a picture was judged before; otherwise it now is. */
static litryn_result pdfx_judged(litryn_vector *pictures, const litryn_text_svg_image *im,
                                 bool *judged)
{
    pdfx_picture now = {
        .format = (size_t)im->format, .page = im->pdf_page, .box = (size_t)im->pdf_box};
    memcpy(now.digest, im->digest, sizeof(now.digest));
    const pdfx_picture *held = pictures->data;
    *judged = false;
    for (size_t i = 0; i < pictures->length && !*judged; ++i)
    {
        *judged = held[i].format == now.format && held[i].page == now.page &&
                  held[i].box == now.box && !memcmp(held[i].digest, now.digest, sizeof(now.digest));
    }
    return *judged ? LITRYN_OK : litryn_vector_append(pictures, &now, 1);
}

/* Pages past PDF's 14,400 units (200 inches) on a side, bleed and slug included, which PDF/X-4
 * takes as the limit it is: each \page so written, each \paginate once, at its declaration. */
static litryn_result pdfx_pages(litryn_native_output_check *c, const litryn_native_scene *s)
{
    const litryn_publishing_view *view = &c->document;
    if (s->bleed_status != LITRYN_OK)
    {
        return LITRYN_OK; /* No PDF is written (litryn_native_scene_pdf_begin says why). */
    }
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(s->inspection, &inspection, &work));
    REQUIRE(inspection.pages == s->bleed.length);
    const bool mapped = view->page_count == inspection.pages;
    bool *reported = NULL;
    const size_t flows = mapped ? view->sequence_count : 0;
    if (flows)
    {
        TRY(litryn_allocate(c->allocator, flows, 1, (void **)&reported));
        memset(reported, 0, flows);
    }
    const litryn_text_svg_page_extent *reach = s->bleed.data;
    const litryn_layout_unit most = (litryn_layout_unit)200 << 32;
    litryn_result r = LITRYN_OK;
    for (size_t p = 0; r == LITRYN_OK && p < inspection.pages; ++p)
    {
        const litryn_page_box *box = &inspection.page_boxes[p];
        const litryn_text_svg_page_extent *e = &reach[p];
        /* Each term is a page's paper or reach, far inside int64's range. */
        if (box->paper_width + e->media[1] + e->media[3] <= most &&
            box->paper_height + e->media[0] + e->media[2] <= most)
        {
            continue;
        }
        litryn_authored_origin at = {.start = SIZE_MAX};
        if (mapped)
        {
            const litryn_publishing_page *page =
                litryn_publishing_page_definition_at(view->order, p);
            const size_t flow = page->sequence;
            if (flow < flows && reported[flow])
            {
                continue;
            }
            if (flow < flows)
            {
                reported[flow] = true;
            }
            at = pdfx_written(flow < flows ? view->sequences[flow].declaration : page->declaration);
        }
        r = output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_PAGE_SIZE, at);
    }
    if (reported)
    {
        litryn_deallocate(c->allocator, reported, flows, 1);
    }
    return r;
}

litryn_result litryn_native_scene_face_uses(const litryn_native_scene *s, litryn_allocator a,
                                            litryn_vector *faces)
{
    REQUIRE(s && faces && litryn_allocator_is_valid(a));
    if (!faces->element_size)
    {
        TRY(litryn_vector_init(faces, a, sizeof(litryn_u64), _Alignof(litryn_u64)));
    }
    const child *children = s->children.data;
    for (size_t c = 0; c < s->children.length; ++c)
    {
        const litryn_text_display_view *d = &children[c].display;
        litryn_text_display_records_reader records = litryn_text_display_read_records(d, 0);
        litryn_u64 last = 0; /* No face value is zero. */
        for (size_t i = 0; i < d->draw_count; ++i)
        {
            const litryn_u64 face = litryn_font_face_outlines(
                litryn_text_display_read_draw(&records, i).geometry.face.value);
            if (face == last)
            {
                continue;
            }
            last = face;
            /* By binary search: a document draws in few faces. */
            const litryn_u64 *held = faces->data;
            size_t low = 0;
            size_t high = faces->length;
            while (low < high)
            {
                const size_t mid = low + (high - low) / 2;
                if (held[mid] < face)
                {
                    low = mid + 1;
                }
                else
                {
                    high = mid;
                }
            }
            if (low < faces->length && held[low] == face)
            {
                continue;
            }
            TRY(litryn_vector_append(faces, &face, 1));
            litryn_u64 *at = faces->data;
            memmove(at + low + 1, at + low, (faces->length - 1 - low) * sizeof(*at));
            at[low] = face;
        }
    }
    return LITRYN_OK;
}

/* What PDF/X-4 asks of the document itself: its profile, title, identity and page sizes. */
static litryn_result pdfx_document(litryn_native_output_check *c, const litryn_native_scene *s)
{
    const litryn_publishing_view *view = &c->document;
    /* What the document lacks is at its \document, unlocated with none to write it in. */
    const litryn_authored_origin document = pdfx_written(view->document_origin);
    if (!s->cmyk_profile.length)
    {
        TRY(output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_PROFILE, document));
    }
    else if (!litryn_text_svg_pdfx_profile(s->cmyk_profile.data, s->cmyk_profile.length))
    {
        TRY(output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_OUTPUT_PROFILE,
                           view->cmyk_profile_origin));
    }
    else
    {
        const unsigned char *b = s->cmyk_profile.data; /* Its header is whole (132 bytes). */
        TRY(pdfx_warn(c, (uint32_t)b[8] << 24 | (uint32_t)b[9] << 16 | (uint32_t)b[10] << 8 | b[11],
                      view->cmyk_profile_origin));
    }
    if (!s->identity_length[0])
    {
        TRY(output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_TITLE, document));
    }
    /* A string may write a control character as \u{...}, which XML cannot carry: at each field's
     * value so written. */
    for (size_t i = 0; i < 4; ++i)
    {
        if (!litryn_text_svg_pdfx_text((const unsigned char *)s->document_identity.data +
                                           s->identity_at[i],
                                       s->identity_length[i]))
        {
            TRY(output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_IDENTITY,
                               pdfx_written(view->identity_origin[i])));
        }
    }
    return pdfx_pages(c, s);
}

/* One picture, at its \image: an embedded ICC profile of a version X-4 does not take, or of 4.3 or
 * 4.4 (a warning); a placed PDF page's content. */
static litryn_result pdfx_picture_check(litryn_native_output_check *c,
                                        const litryn_text_svg_graphic *record)
{
    const litryn_text_svg_image *im = &record->image;
    const litryn_authored_origin at = pdfx_image_at(&c->document, record);
    if (im->format != LITRYN_TEXT_SVG_PDF)
    {
        return !litryn_text_svg_pdfx_image(im)
                   ? output_problem(c, LITRYN_PUBLISHING_HINT_PDFX_IMAGE_PROFILE, at)
               : im->colour.space == LITRYN_IMAGE_ICC ? pdfx_warn(c, im->colour.profile_version, at)
                                                      : LITRYN_OK;
    }
    unsigned flags = 0;
    litryn_pdf_refusal why;
    const litryn_result read =
        litryn_pdf_page_pdfx(c->allocator, im->encoded, im->bytes, im->pdf_page ? im->pdf_page : 1,
                             (litryn_pdf_box)im->pdf_box, SIZE_MAX, &flags, &why);
    if (read == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return read;
    }
    if (read != LITRYN_OK)
    {
        flags = LITRYN_PDF_X_UNREAD;
    }
    static const litryn_publishing_hint hints[3] = {LITRYN_PUBLISHING_HINT_PDFX_PLACED_RGB,
                                                    LITRYN_PUBLISHING_HINT_PDFX_PLACED_FORBIDDEN,
                                                    LITRYN_PUBLISHING_HINT_PDFX_PLACED_UNREAD};
    for (unsigned bit = 0; bit < 3; ++bit)
    {
        if (flags & (1u << bit))
        {
            TRY(output_problem(c, hints[bit], at));
        }
    }
    /* Its profiles of 4.3 and 4.4, one warning a version. */
    if (flags & LITRYN_PDF_X_ICC_43)
    {
        TRY(pdfx_warn(c, 0x04300000u, at));
    }
    return flags & LITRYN_PDF_X_ICC_44 ? pdfx_warn(c, 0x04400000u, at) : LITRYN_OK;
}

/* Whether a face's licence keeps its outlines out of output and the person holds none to embed its
 * file (its digest is none of those licensed). */
static bool embedding_refused(const litryn_native_output_check *c,
                              const litryn_publishing_font *font)
{
    bool refused = font->embedding == LITRYN_FONT_EMBEDDING_RESTRICTED;
    for (size_t i = 0; refused && i < c->licensed_count; ++i)
    {
        refused = memcmp(c->licensed + 32 * i, font->digest, 32) != 0;
    }
    return refused;
}

litryn_result litryn_native_output_check_begin(litryn_native_output_check *c,
                                               const litryn_native_scene *s,
                                               const litryn_publishing *publishing,
                                               litryn_allocator a, bool x4,
                                               const unsigned char *licensed, size_t licensed_count)
{
    litryn_publishing_view view;
    if (!c || !s || !publishing || (licensed_count && !licensed) || !litryn_allocator_is_valid(a) ||
        litryn_publishing_get(publishing, &view) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *c = (litryn_native_output_check){.allocator = a,
                                      .document = view,
                                      .x4 = x4,
                                      .licensed = licensed,
                                      .licensed_count = licensed_count};
    /* None allocates: they cannot fail for a valid allocator. */
    (void)litryn_vector_init(&c->faces, a, sizeof(litryn_u64), _Alignof(litryn_u64));
    (void)litryn_vector_init(&c->pictures, a, sizeof(pdfx_picture), _Alignof(pdfx_picture));
    (void)litryn_vector_init(&c->problems, a, sizeof(litryn_native_output_problem),
                             _Alignof(litryn_native_output_problem));
    (void)litryn_vector_init(&c->warnings, a, sizeof(litryn_native_pdfx_warning),
                             _Alignof(litryn_native_pdfx_warning));
    for (size_t i = 0; i < view.font_count && !c->restricted; ++i)
    {
        c->restricted = embedding_refused(c, &view.fonts[i]);
    }
    const litryn_result r = x4 ? pdfx_document(c, s) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        litryn_native_output_check_release(c);
    }
    return r;
}

litryn_result litryn_native_output_check_pages(litryn_native_output_check *c,
                                               const litryn_native_scene *s, size_t first,
                                               size_t count)
{
    REQUIRE(c && s);
    if (c->restricted) /* Without one there is nothing to look for: no scene walk. */
    {
        TRY(litryn_native_scene_face_uses(s, c->allocator, &c->faces));
    }
    const litryn_text_svg_graphic *records = s->graphics.data;
    for (size_t i = 0; c->x4 && i < s->graphics.length; ++i)
    {
        const litryn_text_svg_graphic *g = &records[i];
        bool judged = true;
        if (g->op == LITRYN_TEXT_SVG_PAINT && !g->omitted && g->image.encoded && g->page >= first &&
            g->page - first < count)
        {
            TRY(pdfx_judged(&c->pictures, &g->image, &judged));
        }
        if (!judged)
        {
            TRY(pdfx_picture_check(c, g));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_output_check_end(litryn_native_output_check *c)
{
    REQUIRE(c);
    const litryn_u64 *drawn = c->faces.data;
    size_t found = 0;
    for (size_t i = 0; c->restricted && i < c->document.font_count; ++i)
    {
        const litryn_publishing_font *font = &c->document.fonts[i];
        bool used = false;
        for (size_t k = 0; k < c->faces.length && !used; ++k)
        {
            used = litryn_font_face_id(drawn[k]) == i + 1;
        }
        if (used && embedding_refused(c, font))
        {
            TRY(output_problem(c, LITRYN_PUBLISHING_HINT_FONT_EMBEDDING, font->declaration));
            /* The faces come first, in declaration order. */
            litryn_native_output_problem *at = c->problems.data;
            const litryn_native_output_problem last = at[c->problems.length - 1];
            memmove(at + found + 1, at + found, (c->problems.length - 1 - found) * sizeof(*at));
            at[found++] = last;
        }
    }
    return LITRYN_OK;
}

void litryn_native_output_check_release(litryn_native_output_check *c)
{
    if (c)
    {
        litryn_vector_destroy(&c->faces);
        litryn_vector_destroy(&c->pictures);
        litryn_vector_destroy(&c->problems);
        litryn_vector_destroy(&c->warnings);
        *c = (litryn_native_output_check){0};
    }
}

litryn_result litryn_native_scene_image_uses(const litryn_native_scene *s, litryn_allocator a,
                                             size_t first, size_t count, litryn_vector *out)
{
    REQUIRE(s && out && litryn_allocator_is_valid(a));
    if (!out->element_size)
    {
        TRY(litryn_vector_init(out, a, sizeof(litryn_native_image_use),
                               _Alignof(litryn_native_image_use)));
    }
    const litryn_text_svg_graphic *records = s->graphics.data;
    litryn_vector maps;
    TRY(litryn_vector_init(&maps, a, sizeof(litryn_affine), _Alignof(litryn_affine)));
    const litryn_affine identity = litryn_affine_identity();
    litryn_result r = litryn_vector_append(&maps, &identity, 1);
    size_t masked = 0; /* MASK_OPENs open: a mask's pictures are not seen as pictures. */
    for (size_t i = 0; r == LITRYN_OK && i < s->graphics.length; ++i)
    {
        const litryn_text_svg_graphic *g = &records[i];
        const litryn_affine *top = (const litryn_affine *)maps.data + maps.length - 1;
        if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            litryn_affine next;
            masked += g->op == LITRYN_TEXT_SVG_MASK_OPEN;
            r = litryn_affine_multiply(top, &g->scope.matrix, &next);
            r = r == LITRYN_OK ? litryn_vector_append(&maps, &next, 1) : r;
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            if (maps.length < 2 || (g->op == LITRYN_TEXT_SVG_MASK_CLOSE && !masked))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            masked -= g->op == LITRYN_TEXT_SVG_MASK_CLOSE;
            --maps.length;
            continue;
        }
        if (masked || g->page < first || g->page - first >= count || !g->image.encoded ||
            g->image.interpolate ||
            (g->image.format != LITRYN_TEXT_SVG_PNG && g->image.format != LITRYN_TEXT_SVG_JPEG &&
             g->image.format != LITRYN_TEXT_SVG_TIFF))
        {
            continue;
        }
        /* The picture as shown: EXIF's orientations 5 to 8 turn its stored axes. */
        const bool turned = g->image.colour.orientation >= 5;
        const uint32_t wide = turned ? g->image.height : g->image.width;
        const uint32_t tall = turned ? g->image.width : g->image.height;
        litryn_native_image_use use = {.page = g->page, .source = g->source, .omitted = g->omitted};
        memcpy(use.digest, g->image.digest, sizeof(use.digest));
        const uint32_t pixels[2] = {wide, tall};
        litryn_native_image_resolution(top, g->image.image, pixels, use.ppi);
        r = litryn_vector_append(out, &use, 1);
    }
    litryn_vector_destroy(&maps);
    return r;
}
