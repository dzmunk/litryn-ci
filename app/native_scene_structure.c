/* The one structure a reader reads, from each story's semantic lists in reading order. */
#include "native_scene_structure.h"
#include "math_mathml.h"
#include <string.h>

void litryn_native_scene_structure_release(litryn_native_scene_structure *t)
{
    const litryn_allocator allocator = t->allocator;
    if (!litryn_allocator_is_valid(allocator))
    {
        *t = (litryn_native_scene_structure){0};
        return;
    }
    litryn_vector_destroy(&t->mathml);
    litryn_deallocate(allocator, t->tag_base, t->base_bytes, _Alignof(size_t));
    litryn_deallocate(allocator, t->spans, t->span_bytes, _Alignof(litryn_text_svg_span));
    litryn_deallocate(allocator, t->formulas, t->formula_bytes, _Alignof(litryn_text_svg_formula));
    litryn_deallocate(allocator, t->line_tags, t->line_tag_bytes, _Alignof(size_t));
    litryn_deallocate(allocator, t->tags, t->tag_bytes, _Alignof(litryn_text_svg_tag));
    litryn_deallocate(allocator, t->destinations, t->destination_bytes,
                      _Alignof(litryn_text_svg_destination));
    litryn_deallocate(allocator, t->links, t->link_bytes, _Alignof(litryn_text_svg_link));
    litryn_deallocate(allocator, t->logical, t->logical_bytes, _Alignof(size_t));
    *t = (litryn_native_scene_structure){0};
}

litryn_result litryn_native_scene_structure_make(const litryn_native_scene *s,
                                                 litryn_allocator allocator, size_t room,
                                                 const size_t *first,
                                                 const litryn_native_semantic_lists *semantic,
                                                 litryn_native_scene_structure *out)
{
    REQUIRE(s && out && litryn_allocator_is_valid(allocator));
    *out = (litryn_native_scene_structure){.allocator = allocator};
    const size_t count = s->line_count;
    REQUIRE(!s->children.length || (first && semantic));
    /* How the lines read and where its links go: reading order, the global line of each child's
     * local line, then the link and destination records. */
    const size_t logical_count = count;
    const child *held = s->children.data;
    size_t link_count = 0;
    size_t formula_count = 0;
    size_t span_count = 0;
    size_t label_count = 0;
    size_t tag_count = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        link_count += semantic[i].links.length;
        formula_count += semantic[i].formulas.length;
        span_count += i >= s->single_story_count ? 0 : semantic[i].spans.length;
        label_count += held[i].owner->placed.length;
        tag_count += i >= s->single_story_count ? 0 : semantic[i].tags.length;
    }
    const size_t pictures = s->page_pictures.length;
    if (pictures > SIZE_MAX - tag_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    tag_count += pictures;
    if (s->places.length > SIZE_MAX - label_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    label_count += s->places.length;
    const size_t scratch_limit = room;
    if (logical_count > scratch_limit / (2 * sizeof(size_t)) ||
        link_count >
            (scratch_limit - logical_count * 2 * sizeof(size_t)) / sizeof(litryn_text_svg_link) ||
        label_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                       link_count * sizeof(litryn_text_svg_link)) /
                          sizeof(litryn_text_svg_destination) ||
        tag_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                     link_count * sizeof(litryn_text_svg_link) -
                     label_count * sizeof(litryn_text_svg_destination)) /
                        (sizeof(litryn_text_svg_tag) + sizeof(size_t)) ||
        logical_count > (scratch_limit - logical_count * 2 * sizeof(size_t) -
                         link_count * sizeof(litryn_text_svg_link) -
                         label_count * sizeof(litryn_text_svg_destination) -
                         tag_count * sizeof(litryn_text_svg_tag)) /
                            sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t logical_bytes = logical_count * 2 * sizeof(size_t);
    /* Tables the loops below fill hold at least one entry, so they exist whenever the loops run. */
    const size_t link_bytes = (link_count ? link_count : 1) * sizeof(litryn_text_svg_link);
    const size_t destination_bytes =
        (label_count ? label_count : 1) * sizeof(litryn_text_svg_destination);
    const size_t tag_bytes = tag_count * sizeof(litryn_text_svg_tag);
    const size_t line_tag_bytes = logical_count * sizeof(size_t);
    if (formula_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes -
                         tag_bytes - line_tag_bytes) /
                            sizeof(litryn_text_svg_formula))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t formula_bytes = formula_count * sizeof(litryn_text_svg_formula);
    if (span_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes - tag_bytes -
                      line_tag_bytes - formula_bytes) /
                         sizeof(litryn_text_svg_span))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t span_bytes = span_count * sizeof(litryn_text_svg_span);
    /* Each child's first tag: sized to the children (DEVELOPMENT "No artificial limits"). */
    const size_t story_count = s->children.length;
    if (story_count > (scratch_limit - logical_bytes - link_bytes - destination_bytes - tag_bytes -
                       line_tag_bytes - formula_bytes - span_bytes) /
                          sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t base_bytes = (story_count ? story_count : 1) * sizeof(size_t);
    const size_t bytes = logical_bytes + link_bytes + destination_bytes + tag_bytes +
                         line_tag_bytes + formula_bytes + span_bytes + base_bytes;
    /* The tables sized up to one entry above hold that entry within the bound too, and leave the
     * writer some of it. */
    if (bytes >= room)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result status = LITRYN_OK;
    if (logical_bytes)
    {
        status =
            litryn_allocate(allocator, logical_bytes, _Alignof(size_t), (void **)&out->logical);
        out->logical_bytes = status == LITRYN_OK ? logical_bytes : 0;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(allocator, link_bytes, _Alignof(litryn_text_svg_link),
                                 (void **)&out->links);
        out->link_bytes = status == LITRYN_OK ? link_bytes : 0;
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_allocate(allocator, destination_bytes, _Alignof(litryn_text_svg_destination),
                            (void **)&out->destinations);
        out->destination_bytes = status == LITRYN_OK ? destination_bytes : 0;
    }
    if (status == LITRYN_OK && tag_count)
    {
        status = litryn_allocate(allocator, tag_bytes, _Alignof(litryn_text_svg_tag),
                                 (void **)&out->tags);
        out->tag_bytes = status == LITRYN_OK ? tag_bytes : 0;
    }
    if (status == LITRYN_OK && line_tag_bytes)
    {
        status =
            litryn_allocate(allocator, line_tag_bytes, _Alignof(size_t), (void **)&out->line_tags);
        out->line_tag_bytes = status == LITRYN_OK ? line_tag_bytes : 0;
    }
    if (status == LITRYN_OK && formula_bytes)
    {
        status = litryn_allocate(allocator, formula_bytes, _Alignof(litryn_text_svg_formula),
                                 (void **)&out->formulas);
        out->formula_bytes = status == LITRYN_OK ? formula_bytes : 0;
    }
    if (status == LITRYN_OK && span_bytes)
    {
        status = litryn_allocate(allocator, span_bytes, _Alignof(litryn_text_svg_span),
                                 (void **)&out->spans);
        out->span_bytes = status == LITRYN_OK ? span_bytes : 0;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(allocator, base_bytes, _Alignof(size_t), (void **)&out->tag_base);
        out->base_bytes = status == LITRYN_OK ? base_bytes : 0;
        if (status == LITRYN_OK)
        {
            memset(out->tag_base, 0, base_bytes);
        }
    }
    /* Each Formula's MathML, its associated file. */
    const litryn_result mathml_made = litryn_vector_init(&out->mathml, allocator, 1, 1);
    status = status == LITRYN_OK ? mathml_made : status;
    if (status == LITRYN_OK &&
        (!out->tag_base || !out->links || !out->destinations || (tag_count && !out->tags)))
    {
        status = LITRYN_ERROR_OUT_OF_MEMORY; /* Each holds at least one entry when allocated. */
    }
    if (status != LITRYN_OK)
    {
        litryn_native_scene_structure_release(out);
        return status;
    }
    out->bytes = bytes;
    const litryn_native_scene_run *runs = s->runs.data;
    const child *children = s->children.data;
    size_t at_run = 0;
    size_t *logical = out->logical;
    litryn_text_svg_link *links = out->links;
    litryn_text_svg_destination *destinations = out->destinations;
    litryn_text_svg_tag *tags = out->tags;
    size_t *line_tags = out->line_tags;
    litryn_text_svg_formula *formulas = out->formulas;
    litryn_text_svg_span *spans = out->spans;
    size_t *tag_base = out->tag_base;
    if (logical)
    {
        /* Which global line each child's local line became, then the children's source lines in
         * reading order. Generated continuation changes neither: it is the same story. */
        size_t *global = logical + count;
        for (size_t k = 0; k < s->runs.length; ++k)
        {
            for (size_t i = 0; i < runs[k].count; ++i)
            {
                global[first[runs[k].owner.story] + runs[k].owner.local + i] =
                    runs[k].first_line + i;
            }
        }
        size_t at = 0;
        for (size_t r = 0; r < s->children.length; ++r)
        {
            const size_t story = r < s->single_story_count ? s->reading[r] : r;
            const litryn_text_display_view *display = &children[story].display;
            for (size_t k = 0; k < display->line_count; ++k)
            {
                logical[at++] = global[first[story] + litryn_text_display_source_line(display, k)];
            }
        }
    }
    /* Labels are document-wide, and copies repeat them: the first placed in reading order is
     * where they lead. A link whose target has no place, an overset one, stays plain text. */
    size_t destination_count = 0;
    for (size_t r = 0; logical && r < s->children.length; ++r)
    {
        const size_t story = r < s->single_story_count ? s->reading[r] : r;
        const litryn_native_place *placed = children[story].owner->placed.data;
        for (size_t k = 0; k < children[story].owner->placed.length; ++k)
        {
            if (!placed[k].label[0])
            {
                continue;
            }
            /* Output has no place on a non-printing layer to lead to. */
            const size_t at_line = logical[count + first[story] + placed[k].line];
            bool known =
                litryn_native_scene_run_at(runs, s->runs.length, at_line, &at_run)->non_printing;
            for (size_t i = 0; i < destination_count && !known; ++i)
            {
                known = !strcmp(destinations[i].name, placed[k].label);
            }
            if (!known)
            {
                destinations[destination_count++] =
                    (litryn_text_svg_destination){.name = placed[k].label,
                                                  .role = (litryn_text_svg_role)placed[k].role,
                                                  .line = at_line};
            }
        }
    }
    /* Then each page, frame, story and paginate a link names: a story's first line, if it has a
     * printing one; a frame's page and point; a page whole. */
    const scene_place *places = s->places.data;
    for (size_t k = 0; logical && k < s->places.length; ++k)
    {
        litryn_text_svg_destination d = {.name = places[k].label,
                                         .role = LITRYN_TEXT_SVG_ROLE_COUNT,
                                         .line = SIZE_MAX,
                                         .page = places[k].row,
                                         .left = places[k].at[0],
                                         .top = places[k].at[1],
                                         .fit = places[k].kind == LITRYN_PUBLISHING_ELEMENT_PAGE};
        if (places[k].kind == LITRYN_PUBLISHING_ELEMENT_STORY)
        {
            const size_t story = places[k].row;
            if (story >= s->children.length || !children[story].display.line_count)
            {
                continue;
            }
            d.line = logical[count + first[story]];
            if (litryn_native_scene_run_at(runs, s->runs.length, d.line, &at_run)->non_printing)
            {
                continue;
            }
        }
        else if (places[k].row >= s->page_labels.length)
        {
            continue;
        }
        bool known = false;
        for (size_t i = 0; i < destination_count && !known; ++i)
        {
            known = !strcmp(destinations[i].name, d.name);
        }
        if (!known)
        {
            destinations[destination_count++] = d;
        }
    }
    /* Elements of the document's text in reading order. */
    size_t tags_used = 0;
    const unsigned char *language = NULL;
    size_t language_length = 0;
    for (size_t r = 0; logical && r < s->single_story_count; ++r)
    {
        const size_t story = s->reading[r];
        const litryn_native_semantic_lists *lists = &semantic[story];
        const unsigned char *text = lists->bytes.data;
        if (!language && lists->language_length)
        {
            if (!text || lists->language >= lists->bytes.length ||
                lists->language_length > lists->bytes.length - lists->language)
            {
                litryn_native_scene_structure_release(out);
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            language = text + lists->language;
            language_length = lists->language_length;
        }
        tag_base[story] = tags_used;
        const litryn_native_tag *from = lists->tags.data;
        for (size_t k = 0; k < lists->tags.length; ++k)
        {
            /* A Span's language is its paragraph's other one, whatever the document's. */
            const bool own_language = from[k].language_length &&
                                      (from[k].role == LITRYN_TEXT_SVG_ROLE_SPAN ||
                                       from[k].language_length != language_length ||
                                       memcmp(text + from[k].language, language, language_length));
            litryn_text_svg_tag tag = {
                .role = (litryn_text_svg_role)from[k].role,
                .level = from[k].level,
                .parent = from[k].parent == SIZE_MAX ? SIZE_MAX : from[k].parent + tag_base[story],
                .key = from[k].key,
                .alt = from[k].has_alt ? text + from[k].alt : NULL,
                .alt_length = from[k].alt_length,
                .language = own_language ? text + from[k].language : NULL,
                .language_length = own_language ? from[k].language_length : 0,
                .boxed = from[k].boxed,
                .page_box = from[k].page_box,
                .line = !from[k].boxed ? 0
                        : from[k].page_box
                            ? litryn_text_stand_page(children[story].stand,
                                                     (litryn_text_page){from[k].line})
                            : logical[count + first[story] + from[k].line],
                .row_span = from[k].row_span,
                .column_span = from[k].column_span,
                .continues = from[k].continues,
                .title = from[k].title_length ? text + from[k].title : NULL,
                .title_length = from[k].title_length};
            memcpy(tag.box, from[k].box, sizeof(tag.box));
            tags[tags_used++] = tag;
        }
    }
    for (size_t k = 0; logical && k < s->runs.length; ++k)
    {
        const size_t story = runs[k].owner.story;
        const litryn_vector *local = &semantic[story].line_tags;
        for (size_t i = 0; i < runs[k].count; ++i)
        {
            const size_t line = runs[k].owner.local + i;
            const size_t tag = story >= s->single_story_count || line >= local->length
                                   ? SIZE_MAX
                                   : ((const size_t *)local->data)[line];
            line_tags[runs[k].first_line + i] = tag == SIZE_MAX ? SIZE_MAX : tag + tag_base[story];
        }
    }
    size_t kept_links = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_link *from = semantic[i].links.data;
        for (size_t k = 0; k < semantic[i].links.length; ++k)
        {
            const char *destination = NULL;
            for (size_t d = 0; d < destination_count && from[k].label[0] && !destination; ++d)
            {
                destination =
                    !strcmp(destinations[d].name, from[k].label) ? destinations[d].name : NULL;
            }
            if (destination || from[k].uri_length)
            {
                links[kept_links++] = (litryn_text_svg_link){
                    i,
                    from[k].logical_start,
                    from[k].logical_length,
                    i >= s->single_story_count || from[k].tag == SIZE_MAX
                        ? SIZE_MAX
                        : from[k].tag + tag_base[i],
                    (const unsigned char *)semantic[i].bytes.data + from[k].uri,
                    from[k].uri_length,
                    destination};
            }
        }
    }
    /* Furniture's maths reads as its notation too, in no element. */
    size_t kept_formulas = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_formula *from = semantic[i].formulas.data;
        for (size_t k = 0; k < semantic[i].formulas.length; ++k)
        {
            formulas[kept_formulas++] = (litryn_text_svg_formula){
                i,
                from[k].logical_start,
                from[k].logical_length,
                i >= s->single_story_count ? SIZE_MAX : from[k].tag + tag_base[i],
                (const unsigned char *)semantic[i].bytes.data + from[k].text,
                from[k].text_length};
        }
    }
    /* Each Formula's MathML (LANGUAGE §12), from its TeX: parsed again here, where only a PDF
     * is written, never while a page is set. Furniture's maths is in no element. */
    for (size_t i = 0; logical && i < s->children.length && status == LITRYN_OK; ++i)
    {
        const litryn_native_formula *from = semantic[i].formulas.data;
        for (size_t k = 0; i < s->single_story_count && k < semantic[i].formulas.length; ++k)
        {
            const unsigned char *notation =
                (const unsigned char *)semantic[i].bytes.data + from[k].text;
            litryn_math_tree tree = {0};
            litryn_math_parse_report report;
            status = litryn_math_parse(allocator, notation, from[k].text_length, from[k].display,
                                       &tree, &report);
            const size_t at = out->mathml.length;
            if (status == LITRYN_OK && report.problem == LITRYN_MATH_PARSED)
            {
                status = litryn_math_mathml(&tree, notation, from[k].text_length, from[k].display,
                                            &out->mathml);
            }
            litryn_math_tree_destroy(&tree);
            if (status != LITRYN_OK)
            {
                break;
            }
            tags[from[k].tag + tag_base[i]].mathml_length = out->mathml.length - at;
        }
    }
    if (status == LITRYN_OK && out->mathml.capacity >= room - bytes)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK)
    {
        litryn_native_scene_structure_release(out);
        return status;
    }
    size_t mathml_at = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_formula *from = semantic[i].formulas.data;
        for (size_t k = 0; i < s->single_story_count && k < semantic[i].formulas.length; ++k)
        {
            litryn_text_svg_tag *tag = &tags[from[k].tag + tag_base[i]];
            tag->mathml =
                tag->mathml_length ? (const unsigned char *)out->mathml.data + mathml_at : NULL;
            mathml_at += tag->mathml_length;
        }
    }
    size_t kept_spans = 0;
    for (size_t i = 0; logical && i < s->children.length; ++i)
    {
        const litryn_native_span *from = semantic[i].spans.data;
        for (size_t k = 0; i < s->single_story_count && k < semantic[i].spans.length; ++k)
        {
            spans[kept_spans++] = (litryn_text_svg_span){
                i, from[k].logical_start, from[k].logical_length, from[k].tag + tag_base[i]};
        }
    }
    if (pictures)
    {
        memcpy(tags + tags_used, s->page_pictures.data, pictures * sizeof(*tags));
        tags_used += pictures;
    }
    out->structure = (litryn_text_svg_structure){.logical = logical,
                                                 .page_pictures = pictures,
                                                 .links = links,
                                                 .link_count = kept_links,
                                                 .formulas = formulas,
                                                 .formula_count = kept_formulas,
                                                 .spans = spans,
                                                 .span_count = kept_spans,
                                                 .destinations = destinations,
                                                 .destination_count = destination_count,
                                                 .tags = tags,
                                                 .tag_count = tags_used,
                                                 .line_tags = line_tags,
                                                 .language = language,
                                                 .language_length = language_length};
    for (size_t i = 0; i < 4; ++i)
    {
        out->structure.identity[i] =
            (const unsigned char *)s->document_identity.data + s->identity_at[i];
        out->structure.identity_length[i] = s->identity_length[i];
    }
    out->structure.page_labels = s->page_labels.data;
    out->structure.page_label_count = s->page_labels.length;
    return LITRYN_OK;
}
