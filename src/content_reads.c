#include "content_reads.h"
#include "content_realize.h"
#include <string.h>

bool litryn_listing_has(const litryn_semantic_index *index, unsigned what,
                        const litryn_semantic_entry *e)
{
    const bool headings = litryn_listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    const bool figures = litryn_listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
    return e->reading && e->listed && (!figures || e->numbered) &&
           (!headings || e->level <= what >> 2) &&
           (e->title[0] || (!headings && litryn_semantic_labelled(index, e)));
}

/* A contents entry's value (LITRYN_READ_ENTRY; `own` with a label): its level, its number, a NUL
 * and its title. */
static litryn_result entry_value(const litryn_readings *from, const litryn_semantic_entry *e,
                                 const litryn_label_digits *own, litryn_vector *out)
{
    const unsigned char level = (unsigned char)(e->level < 255 ? e->level : 255);
    litryn_result s = litryn_vector_append(out, &level, 1);
    const size_t number = out->length;
    s = s == LITRYN_OK ? litryn_semantic_label(from->index, from->near, e, out, NULL) : s;
    if (s == LITRYN_OK && own)
    {
        litryn_label_digits_mark(own, (unsigned char *)out->data + number, out->length - number);
    }
    s = s == LITRYN_OK ? litryn_vector_append(out, "", 1) : s;
    return s == LITRYN_OK ? litryn_vector_append(out, e->title, strlen(e->title)) : s;
}

/* An entry's bytes in a listing's value: its element, its level, and a figure's kind after them. */
#define LISTED_BYTES (sizeof(litryn_u64) + 1)

/* Which entries a contents lists (LITRYN_READ_LISTING, `what` litryn_listed_what), in logical
 * order: the figures of every kind, for one kind's. */
static litryn_result listing_value(const litryn_semantic_index *index, unsigned what,
                                   litryn_vector *out)
{
    const litryn_semantic_kind kind = litryn_listed_kind(what);
    litryn_semantic_cursor at = litryn_semantic_from(index, 0, 1u << kind);
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&at)) != NULL;)
    {
        if (!litryn_listing_has(index, what, e))
        {
            continue;
        }
        const litryn_u64 element = litryn_semantic_element(e->node, e->made);
        unsigned char listed[LISTED_BYTES];
        memcpy(listed, &element, sizeof(element));
        listed[sizeof(element)] = (unsigned char)(e->level < 255 ? e->level : 255);
        litryn_result s = litryn_vector_append(out, listed, sizeof(listed));
        if (s == LITRYN_OK && kind == LITRYN_SEMANTIC_FIGURE)
        {
            s = litryn_vector_append(out, e->figure_kind, strlen(e->figure_kind) + 1);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* Where each entry of listing `what`'s value begins, and at last its length. */
static litryn_result listed_starts(unsigned what, const unsigned char *value, size_t length,
                                   litryn_vector *out)
{
    const bool kinds = litryn_listed_kind(what) == LITRYN_SEMANTIC_FIGURE;
    size_t at = 0;
    while (at < length)
    {
        const litryn_result s = litryn_vector_append(out, &at, 1);
        if (s != LITRYN_OK)
        {
            return s;
        }
        at += LISTED_BYTES;
        at += kinds ? strlen((const char *)value + at) + 1 : 0;
    }
    return litryn_vector_append(out, &at, 1);
}

static bool same_listed(const litryn_listings *l, size_t i, size_t j)
{
    const size_t *x = (const size_t *)l->was_at.data + i;
    const size_t *y = (const size_t *)l->now_at.data + j;
    return x[1] - x[0] == y[1] - y[0] && !memcmp(l->was + x[0], l->now + y[0], x[1] - x[0]);
}

litryn_result litryn_listings_compare(litryn_allocator allocator, unsigned what,
                                      const unsigned char *was, size_t was_length,
                                      const unsigned char *now, size_t now_length,
                                      litryn_listings *l)
{
    *l = (litryn_listings){.was = was, .now = now};
    litryn_result s = litryn_vector_init(&l->was_at, allocator, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_init(&l->now_at, allocator, sizeof(size_t), _Alignof(size_t))
                       : s;
    s = s == LITRYN_OK ? listed_starts(what, was, was_length, &l->was_at) : s;
    s = s == LITRYN_OK ? listed_starts(what, now, now_length, &l->now_at) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    const size_t n = l->was_at.length - 1;
    const size_t m = l->now_at.length - 1;
    const size_t both = n < m ? n : m;
    while (l->leading < both && same_listed(l, l->leading, l->leading))
    {
        ++l->leading;
    }
    while (l->trailing < both - l->leading &&
           same_listed(l, n - 1 - l->trailing, m - 1 - l->trailing))
    {
        ++l->trailing;
    }
    return LITRYN_OK;
}

void litryn_listings_destroy(litryn_listings *l)
{
    litryn_vector_destroy(&l->was_at);
    litryn_vector_destroy(&l->now_at);
}

litryn_u64 litryn_listed_element(const unsigned char *value, size_t at)
{
    litryn_u64 element = 0;
    memcpy(&element, value + at, sizeof(element));
    return element;
}

/* One id's part of an id_value. */
static litryn_result id_part(const litryn_readings *from, bool page, const litryn_semantic_entry *e,
                             const char *id, litryn_vector *out)
{
    litryn_result s;
    if (page)
    {
        const char *set = litryn_semantic_page_of(from->pages, id);
        s = litryn_vector_append(out, id, strlen(id) + 1);
        return s == LITRYN_OK ? litryn_vector_append(out, set, strlen(set) + 1) : s;
    }
    /* Whether an entry has it, and which. */
    const litryn_u64 element = e ? litryn_semantic_element(e->node, e->made) : 0;
    unsigned char what[1 + sizeof(element)] = {e ? 1 : 0};
    memcpy(what + 1, &element, sizeof(element));
    s = litryn_vector_append(out, what, sizeof(what));
    return s == LITRYN_OK ? litryn_vector_append(out, id, strlen(id) + 1) : s;
}

/* What the ids of `key` name, or with `page` the page each was set on, NUL-ended after it: of
 * each id the first entry that has it, else a page, frame, story or paginate of the graph's.
 * Nothing for an id nothing has. */
static litryn_result id_value(const litryn_readings *from, litryn_u64 key, bool page,
                              litryn_vector *out)
{
    litryn_vector entries = {0};
    litryn_vector names = {0};
    litryn_result s =
        litryn_vector_init(&entries, out->allocator, sizeof(const litryn_semantic_entry *),
                           _Alignof(const litryn_semantic_entry *));
    s = s == LITRYN_OK ? litryn_vector_init(&names, out->allocator, 1, 1) : s;
    if (s == LITRYN_OK && page && key == litryn_semantic_id_key(LITRYN_SEMANTIC_PAGE_COUNT))
    {
        s = id_part(from, true, NULL, LITRYN_SEMANTIC_PAGE_COUNT, out);
    }
    s = s == LITRYN_OK ? litryn_semantic_find_key(from->index, key, &entries) : s;
    for (size_t k = 0; s == LITRYN_OK && k < entries.length; ++k)
    {
        const litryn_semantic_entry *e = ((const litryn_semantic_entry *const *)entries.data)[k];
        s = id_part(from, page, e, e->label, out);
    }
    if (s == LITRYN_OK && !entries.length && from->graph)
    {
        s = litryn_publishing_element_names(from->graph, &names);
    }
    for (size_t at = 0; s == LITRYN_OK && at < names.length;)
    {
        const char *id = (const char *)names.data + at;
        s = litryn_semantic_id_key(id) == key ? id_part(from, page, NULL, id, out) : LITRYN_OK;
        at += strlen(id) + 1;
    }
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&names);
    return s;
}

litryn_result litryn_read_field_key(const litryn_readings *from, litryn_authored_handle node,
                                    litryn_semantic_made made, litryn_vector *out)
{
    const litryn_publishing_story *story =
        litryn_publishing_story_at(from->graph, from->story).definition;
    return story ? litryn_typography_field_key(story, from->authored, node, made, out)
                 : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_read_element_key(const litryn_readings *from, litryn_u64 element,
                                      litryn_vector *out)
{
    litryn_u32 place;
    const litryn_authored_handle node = litryn_semantic_element_node(element, &place);
    const litryn_authored_handle none = litryn_authored_handle_null();
    if (!litryn_authored_handle_is_valid(node))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return place ? litryn_read_field_key(from, none,
                                         (litryn_semantic_made){.call = node, .place = place}, out)
                 : litryn_read_field_key(from, node, litryn_semantic_unmade(), out);
}

litryn_result litryn_read_value(const litryn_readings *from, litryn_u64 name,
                                const litryn_label_digits *own, litryn_vector *out, bool *known)
{
    const litryn_semantic_index *index = from->index;
    *known = false;
    if (name >= LITRYN_SEMANTIC_ID_KEYS)
    {
        const bool page = name >= LITRYN_READ_ID_PAGES;
        *known = index != NULL;
        return *known ? id_value(from, page ? name - LITRYN_READ_ID_PAGE : name, page, out)
                      : LITRYN_OK;
    }
    const litryn_u64 element = litryn_read_element(name);
    const unsigned what = litryn_read_what(name) - (own ? LITRYN_READ_LABEL : 0);
    if (what == LITRYN_READ_VALUE)
    {
        litryn_publishing_view view;
        char number[LITRYN_TYPOGRAPHY_NUMBER_SHOWN];
        const char *text = NULL;
        size_t length = 0;
        *known =
            from->graph && element && litryn_publishing_get(from->graph, &view) == LITRYN_OK &&
            litryn_typography_value_shown(&view, (size_t)(element - 1), number, &text, &length) &&
            (text != number || length < sizeof(number));
        return *known ? litryn_vector_append(out, text, length) : LITRYN_OK;
    }
    if (what == LITRYN_READ_STYLE || what == LITRYN_READ_TEXT_STYLE || what == LITRYN_READ_DRAWN)
    {
        const unsigned kind = what == LITRYN_READ_TEXT_STYLE ? LITRYN_READ_STYLE : what;
        *known = true;
        bool changed = false;
        for (size_t k = 0; !changed && k < from->renewed_count; ++k)
        {
            changed = litryn_read_what(from->renewed[k]) == kind &&
                      (!element || litryn_read_element(from->renewed[k]) == element);
        }
        return changed ? litryn_vector_append(out, &(unsigned char){1}, 1) : LITRYN_OK;
    }
    if (what == LITRYN_READ_EXTENT)
    {
        *known = true;
        return LITRYN_OK;
    }
    if (what == LITRYN_READ_INDENT)
    {
        size_t shared = 0;
        litryn_u32 place;
        const litryn_authored_handle body = litryn_semantic_element_node(element, &place);
        const litryn_result s = litryn_typography_listing_indent(from->authored, body, from->source,
                                                                 from->source_id, &shared);
        *known = s == LITRYN_OK;
        return s == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK
               : s != LITRYN_OK ? s
                                : litryn_vector_append(out, &shared, sizeof(shared));
    }
    if (name == litryn_read_date())
    {
        const litryn_u32 date = litryn_typography_date(from->graph, from->date);
        *known = true;
        return litryn_vector_append(out, &date, sizeof(date));
    }
    if (what == LITRYN_READ_FIELD_PAGE)
    {
        /* Its key, then its page in the key's place. */
        const size_t had = out->length;
        const litryn_result s = litryn_read_element_key(from, element, out);
        if (s != LITRYN_OK)
        {
            return s == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : s;
        }
        *known = true;
        const char *page = litryn_semantic_page_of(from->pages, (const char *)out->data + had);
        out->length = had;
        return litryn_vector_append(out, page, strlen(page));
    }
    if (!index)
    {
        return LITRYN_OK;
    }
    if (name == litryn_read_title())
    {
        *known = true;
        return litryn_vector_append(out, index->title, strlen(index->title));
    }
    if (what == LITRYN_READ_LISTING)
    {
        *known = true;
        return listing_value(index, (unsigned)element, out);
    }
    const litryn_semantic_entry *e = litryn_semantic_find_near(index, from->near, element);
    *known = e != NULL;
    const litryn_result held = e && own ? litryn_vector_append(out, own, sizeof(*own)) : LITRYN_OK;
    if (!e || held != LITRYN_OK)
    {
        return held;
    }
    if (what == LITRYN_READ_ENTRY)
    {
        return entry_value(from, e, own, out);
    }
    if (what == LITRYN_READ_ENTRY_PAGE)
    {
        char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
        litryn_semantic_page_entry(e, key);
        const char *page = litryn_semantic_page_of(from->pages, key);
        return litryn_vector_append(out, page, strlen(page));
    }
    const size_t label = out->length;
    litryn_typography_reference_parts parts = {0};
    const litryn_result s =
        what ? litryn_typography_reference_shown(index, from->near, e, what - 1, out, &parts)
             : litryn_semantic_label(index, from->near, e, out, NULL);
    parts.label_length = what ? parts.label_length : out->length - label;
    if (s == LITRYN_OK && own)
    {
        litryn_label_digits_mark(own, (unsigned char *)out->data + label, parts.label_length);
    }
    return s;
}

litryn_u64 litryn_read_labelled(litryn_u64 element, const litryn_typography_shape *s)
{
    const bool number = s->reads == LITRYN_TYPOGRAPHY_READS_NUMBER;
    return number && !s->reference_target                     ? element
           : number || s->reads == LITRYN_TYPOGRAPHY_READS_ID ? s->reference_target
                                                              : 0;
}

bool litryn_read_names(litryn_u64 element, const litryn_typography_shape *s, bool label,
                       litryn_u64 names[2])
{
    const unsigned above = label ? LITRYN_READ_LABEL : 0;
    names[0] = names[1] = 0;
    if (s->shared_value)
    {
        names[0] = litryn_read_name(s->shared_value, LITRYN_READ_VALUE);
        return true;
    }
    switch (s->reads)
    {
        case LITRYN_TYPOGRAPHY_READS_NUMBER:
            names[0] =
                litryn_read_name(litryn_read_labelled(element, s), LITRYN_READ_NUMBER + above);
            return litryn_read_labelled(element, s) != 0;
        case LITRYN_TYPOGRAPHY_READS_ID:
            names[0] = s->reference_key;
            names[1] = s->reference_show
                           ? litryn_read_name(s->reference_target, s->reference_show + above)
                           : 0;
            return !s->reference_show || s->reference_target;
        case LITRYN_TYPOGRAPHY_READS_ID_PAGE:
            names[0] = s->reference_key;
            names[1] = s->reference_key + LITRYN_READ_ID_PAGE;
            return true;
        case LITRYN_TYPOGRAPHY_READS_PAGE_COUNT:
            names[0] = litryn_semantic_id_key(LITRYN_SEMANTIC_PAGE_COUNT) + LITRYN_READ_ID_PAGE;
            return true;
        case LITRYN_TYPOGRAPHY_READS_PAGE:
            names[0] = litryn_read_name(element, LITRYN_READ_FIELD_PAGE);
            return element != 0;
        case LITRYN_TYPOGRAPHY_READS_TITLE:
            names[0] = litryn_read_title();
            return true;
        case LITRYN_TYPOGRAPHY_READS_DATE:
            names[0] = litryn_read_date();
            return true;
        case LITRYN_TYPOGRAPHY_READS_ANSWER:
            return true; /* Recorded where it was asked. */
        default:
            return false;
    }
}

litryn_u64 litryn_read_indent_name(litryn_authored_handle body)
{
    const litryn_semantic_made written = {.call = litryn_authored_handle_null()};
    return litryn_read_name(litryn_semantic_element(body, written), LITRYN_READ_INDENT);
}

litryn_result litryn_styles_read_init(litryn_styles_read *s, litryn_allocator allocator)
{
    const size_t size = sizeof(litryn_style_read);
    const size_t alignment = _Alignof(litryn_style_read);
    const litryn_result status = litryn_vector_init(&s->runs, allocator, size, alignment);
    return status == LITRYN_OK ? litryn_vector_init(&s->open, allocator, size, alignment) : status;
}

void litryn_styles_read_destroy(litryn_styles_read *s)
{
    litryn_vector_destroy(&s->runs);
    litryn_vector_destroy(&s->open);
}

litryn_result litryn_styles_read_add(litryn_styles_read *s, size_t first, litryn_style_read own)
{
    const litryn_style_read run = {
        .name = own.name, .indented = own.indented, .indent = own.indent};
    const litryn_style_read *of = s->runs.data;
    size_t k = first;
    while (k < s->runs.length && of[k].name != own.name)
    {
        ++k;
    }
    const litryn_result status =
        k == s->runs.length ? litryn_vector_append(&s->runs, &run, 1) : LITRYN_OK;
    return status == LITRYN_OK && own.reader ? litryn_vector_append(&s->open, &own, 1) : status;
}

void litryn_styles_read_end(litryn_styles_read *s, size_t depth)
{
    const litryn_style_read *open = s->open.data;
    while (s->open.length && open[s->open.length - 1].depth >= depth)
    {
        --s->open.length;
    }
}

litryn_result litryn_styles_read_run(litryn_styles_read *s, size_t *first)
{
    *first = s->runs.length;
    return litryn_vector_append(&s->runs, s->open.data, s->open.length);
}

bool litryn_style_read_from(const litryn_driver_chunk *c, size_t k, litryn_style_read *own)
{
    const litryn_driver_read *r = &c->reads[k];
    const unsigned what = r->name < LITRYN_SEMANTIC_ID_KEYS ? litryn_read_what(r->name) : 0;
    *own = (litryn_style_read){
        .name = r->name, .reader = r->reader, .indented = what == LITRYN_READ_INDENT};
    if (own->indented)
    {
        memcpy(&own->indent, c->values + r->value, sizeof(own->indent));
    }
    return own->indented || what == LITRYN_READ_STYLE || what == LITRYN_READ_TEXT_STYLE;
}

litryn_result litryn_style_read_declare(const litryn_style_read *r, litryn_driver_build *build)
{
    return litryn_driver_build_read(build, r->name, r->reader, r->indented ? &r->indent : NULL,
                                    r->indented ? sizeof(r->indent) : 0);
}

size_t litryn_read_style_from(const litryn_driver_sequence *chunks, size_t from, unsigned what)
{
    litryn_u64 name = 0;
    return litryn_driver_sequence_name_from(chunks, litryn_read_name(from + 1, what), &name) &&
                   name < litryn_read_name(0, what + 1)
               ? (size_t)litryn_read_element(name) - 1
               : SIZE_MAX;
}

litryn_result litryn_content_styles_read(const litryn_driver_sequence *chunks, litryn_vector *out)
{
    for (size_t from = 0;; ++from)
    {
        const size_t part = litryn_read_style_from(chunks, from, LITRYN_READ_STYLE);
        const size_t text = litryn_read_style_from(chunks, from, LITRYN_READ_TEXT_STYLE);
        from = part < text ? part : text;
        if (from == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_result read = litryn_vector_append(out, &from, 1);
        if (read != LITRYN_OK)
        {
            return read;
        }
    }
}

bool litryn_content_reads_every_style(const litryn_driver_sequence *chunks)
{
    const litryn_u64 every = litryn_read_name(0, LITRYN_READ_STYLE);
    litryn_u64 name = 0;
    return litryn_driver_sequence_name_from(chunks, every, &name) && name == every;
}

bool litryn_content_reads_drawn(const litryn_driver_sequence *chunks)
{
    litryn_u64 name = 0;
    return litryn_driver_sequence_name_from(chunks, litryn_read_name(0, LITRYN_READ_DRAWN),
                                            &name) &&
           litryn_read_what(name) == LITRYN_READ_DRAWN;
}

litryn_u64 litryn_content_style_name(size_t style)
{
    return litryn_read_name(style + 1, LITRYN_READ_STYLE);
}

litryn_u64 litryn_content_drawn_name(const char *picture)
{
    return litryn_read_name(litryn_read_element(litryn_semantic_id_key(picture)),
                            LITRYN_READ_DRAWN);
}

bool litryn_content_reads_index(const litryn_driver_sequence *chunks)
{
    litryn_u64 name = 0;
    return (litryn_driver_sequence_name_from(chunks, 0, &name) &&
            name < litryn_read_name(0, LITRYN_READ_STYLE)) ||
           litryn_driver_sequence_name_from(chunks, LITRYN_SEMANTIC_ID_KEYS, &name);
}

/* A range of one name, appended to `ranges` or joined to the one before it. */
static litryn_result changed_name(litryn_vector *ranges, litryn_u64 name)
{
    litryn_u64 *r = ranges->data;
    const size_t n = ranges->length;
    if (n && r[n - 1] == name)
    {
        r[n - 1] = name + 1;
        return LITRYN_OK;
    }
    if (n && r[n - 1] > name)
    {
        return LITRYN_OK; /* Within the range before (a node listed twice). */
    }
    const litryn_u64 range[2] = {name, name + 1};
    return litryn_vector_append(ranges, range, 2);
}

/* A range of names past those before it. */
static litryn_result changed_range(litryn_vector *ranges, litryn_u64 low, litryn_u64 high)
{
    const litryn_u64 range[2] = {low, high};
    return litryn_vector_append(ranges, range, 2);
}

/* The names by which a chunk reads the elements whose entries changed, those from `above` on: of
 * the ways to read one, those in which a chunk reads any of them. */
static litryn_result changed_elements(const litryn_vector *changed,
                                      const litryn_driver_sequence *chunks, unsigned above,
                                      litryn_vector *out)
{
    const litryn_u64 *elements = changed->data;
    litryn_result status = LITRYN_OK;
    for (unsigned what = LITRYN_READ_NUMBER; changed->length && what <= LITRYN_READ_ENTRY; ++what)
    {
        const litryn_u64 last = litryn_read_name(elements[changed->length - 1], above + what);
        litryn_u64 read = 0;
        const bool any = litryn_driver_sequence_name_from(
                             chunks, litryn_read_name(elements[0], above + what), &read) &&
                         read <= last;
        for (size_t k = 0; any && k < changed->length && status == LITRYN_OK; ++k)
        {
            status = changed_name(out, litryn_read_name(elements[k], above + what));
        }
    }
    return status;
}

litryn_result litryn_reads_changed(const litryn_semantic_changes *x,
                                   const litryn_driver_sequence *chunks, const litryn_u64 *renewed,
                                   size_t renewed_count, litryn_vector *out)
{
    if (!x || !x->stated)
    {
        return LITRYN_OK;
    }
    litryn_result s = changed_elements(&x->changed, chunks, LITRYN_READ_NUMBER, out);
    s = s == LITRYN_OK ? changed_range(out, litryn_read_name(0, LITRYN_READ_ENTRY_PAGE),
                                       litryn_read_name(0, x->listings & LITRYN_SEMANTIC_LISTED
                                                               ? LITRYN_READ_LISTING + 1
                                                               : LITRYN_READ_LISTING))
                       : s;
    s = s == LITRYN_OK ? changed_range(out, litryn_read_name(0, LITRYN_READ_FIELD_PAGE),
                                       litryn_read_name(0, LITRYN_READ_DOCUMENT + 1))
                       : s;
    for (size_t k = 0; k < renewed_count && s == LITRYN_OK; ++k)
    {
        /* The name of them all goes before the first of each kind. */
        const unsigned what = litryn_read_what(renewed[k]);
        s = !k || litryn_read_what(renewed[k - 1]) != what
                ? changed_name(out, litryn_read_name(0, what))
                : s;
        s = s == LITRYN_OK ? changed_name(out, renewed[k]) : s;
    }
    s = s == LITRYN_OK ? changed_elements(&x->changed, chunks, LITRYN_READ_LABEL, out) : s;
    const litryn_u64 *ids = x->ids.data;
    for (size_t k = 0; !x->elements && k < x->ids.length && s == LITRYN_OK; ++k)
    {
        s = changed_name(out, ids[k]);
    }
    return s == LITRYN_OK
               ? changed_range(out, x->elements ? LITRYN_SEMANTIC_ID_KEYS : LITRYN_READ_ID_PAGES,
                               LITRYN_READ_ID_PAGES + LITRYN_READ_ID_PAGE)
               : s;
}
