/* The counters of the numbered semantic index: how each kind of element is numbered by its styles,
 * and one item's records made into a piece, numbered from the counters handed into it. */
#include "record_room.h"
#include "semantic_numbers.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

bool litryn_semantic_same_numbering(const litryn_semantic_numbering *a,
                                    const litryn_semantic_numbering *b)
{
    return a->style == b->style && a->reset == b->reset && a->length == b->length &&
           (!a->length || !memcmp(a->format, b->format, a->length));
}

/* A count's next value: a counter holds 4294967295 at most, and numbers nothing past it. */
static unsigned next_count(unsigned n)
{
    return n == UINT_MAX ? n : n + 1;
}

void litryn_semantic_list_item(const litryn_semantic_list *list, unsigned *next,
                               litryn_semantic_entry *e)
{
    e->numbered = list->numbered;
    e->numbering = list->numbering;
    e->style = list->style;
    e->value = list->numbered ? *next : 0;
    *next = list->numbered ? next_count(*next) : *next;
}

void litryn_semantic_sort_places(size_t *items, size_t count, const void *context,
                                 bool (*before)(const void *context, size_t a, size_t b))
{
    for (size_t start = count / 2, end = count; end > 1;)
    {
        if (start)
        {
            --start;
        }
        else
        {
            --end;
            const size_t top = items[end];
            items[end] = items[0];
            items[0] = top;
        }
        size_t root = start;
        for (;;)
        {
            size_t child = root * 2 + 1;
            if (child >= end)
            {
                break;
            }
            if (child + 1 < end && before(context, items[child], items[child + 1]))
            {
                ++child;
            }
            if (!before(context, items[root], items[child]))
            {
                break;
            }
            const size_t swap = items[root];
            items[root] = items[child];
            items[child] = swap;
            root = child;
        }
    }
}

const char *litryn_semantic_list_bullet(unsigned level)
{
    return level % 3 == 2 ? "\xE2\x80\x93" : "\xE2\x80\xA2"; /* "–" and "•". */
}

/* The built-in numbering of a list at `level` (LANGUAGE "Built-in looks"), repeating every three:
 * "{n}.", "({n:a})" and "{n:i}.". */
static litryn_semantic_numbering list_numbering(unsigned level)
{
    static const struct
    {
        unsigned char style;
        const char *format;
    } levels[] = {{LITRYN_COUNTER_ROMAN, "{n:i}."},
                  {LITRYN_COUNTER_ARABIC, "{n}."},
                  {LITRYN_COUNTER_ALPHA, "({n:a})"}};

    const char *format = levels[level % 3].format;
    return (litryn_semantic_numbering){
        .style = levels[level % 3].style, .format = format, .length = strlen(format)};
}

/* The numbering that applies: its own, else its named style's through `base`, else the `for:`
 * style of its kind (an exact level before any level), else a list's built-in one, else unset. */
static litryn_semantic_numbering numbering_of(const litryn_vector *all,
                                              const litryn_semantic_entry *e, unsigned char command)
{
    if (e->numbering.style)
    {
        return e->numbering;
    }
    const litryn_semantic_style *styles = all->data;
    size_t at = SIZE_MAX;
    for (size_t i = 0; named(e->style) && i < all->length && at == SIZE_MAX; ++i)
    {
        at = same_name(styles[i].id, e->style) ? i : SIZE_MAX;
    }
    for (size_t steps = 0; at < all->length && steps <= all->length; ++steps)
    {
        if (styles[at].numbering.style)
        {
            return styles[at].numbering;
        }
        at = styles[at].base;
    }
    for (int exact = 1; exact >= 0; --exact)
    {
        for (size_t i = 0; i < all->length; ++i)
        {
            const litryn_semantic_style *t = styles + i;
            /* A figure's kind selects as a heading's level does. */
            const bool selected =
                command == 2 ? (exact ? named(t->kind) && same_name(t->kind, e->figure_kind)
                                      : !named(t->kind))
                             : (exact ? t->level == e->level : !t->level);
            if (t->command == command && t->numbering.style && (command != 3 || t->numbered) &&
                selected)
            {
                return t->numbering;
            }
        }
    }
    return command == 3 ? list_numbering(e->level) : (litryn_semantic_numbering){0};
}

/* The `reset-at:` that applies (LANGUAGE §8), found as numbering_of finds the numbering but
 * from the styles that set a reset: zero when none does. */
static unsigned char reset_of(const litryn_vector *all, const litryn_semantic_entry *e,
                              unsigned char command)
{
    const litryn_semantic_style *styles = all->data;
    for (int exact = 1; exact >= 0; --exact)
    {
        for (size_t i = 0; i < all->length; ++i)
        {
            const litryn_semantic_style *t = styles + i;
            const bool selected =
                command == 2 ? (exact ? named(t->kind) && same_name(t->kind, e->figure_kind)
                                      : !named(t->kind))
                             : (exact ? t->level == e->level : !t->level);
            if (t->command == command && t->numbering.reset && selected)
            {
                return t->numbering.reset;
            }
        }
    }
    return 0;
}

/* The lowest heading level a format reads, `{k}`, which restarts its counter; zero for none. */
static unsigned reset_level(const litryn_semantic_numbering *n)
{
    unsigned level = 0;
    for (size_t at = 0; at + 2 < n->length; ++at)
    {
        if (n->format[at] == '{' && n->format[at + 1] >= '1' && n->format[at + 1] <= '6' &&
            n->format[at + 2] == '}')
        {
            const unsigned k = (unsigned)(n->format[at + 1] - '0');
            level = !level || k < level ? k : level;
        }
    }
    return level;
}

/* Where a counter restarts (LANGUAGE §8): at headings of its `reset-at:`'s level or lower when it
 * is set, never for `none`, else at the lowest heading level its format reads. */
static unsigned restart_level(const litryn_vector *styles, const litryn_semantic_entry *plain,
                              unsigned char command)
{
    const unsigned char reset = reset_of(styles, plain, command);
    const litryn_semantic_numbering n = numbering_of(styles, plain, command);
    return reset == LITRYN_SEMANTIC_RESET_NONE ? 0 : reset ? reset : reset_level(&n);
}

void litryn_semantic_rules_drop(rules *r)
{
    if (r && !--r->holders)
    {
        const litryn_allocator a = r->allocator;
        litryn_vector_destroy(&r->styles);
        litryn_vector_destroy(&r->kinds);
        litryn_held_text_destroy(&r->text);
        litryn_deallocate(a, r, sizeof(*r), _Alignof(rules));
    }
}

size_t litryn_semantic_rules_figure(const rules *r, const char *kind)
{
    const figure_rule *kinds = r->kinds.data;
    for (size_t k = 0; k < r->kinds.length; ++k)
    {
        if (same_name(kinds[k].kind, kind))
        {
            return k;
        }
    }
    return SIZE_MAX;
}

litryn_result litryn_semantic_rules_kind(rules *r, const char *kind)
{
    if (litryn_semantic_rules_figure(r, kind) != SIZE_MAX)
    {
        return LITRYN_OK;
    }
    figure_rule made = {0};
    TRY(litryn_held_text_copy(&r->text, kind, &made.kind));
    const char *name = named(kind) ? kind : "figure";
    const size_t length = strlen(name);
    char *fallback = NULL;
    TRY(litryn_held_text_make(&r->text, length + 4, &fallback));
    memcpy(fallback, name, length);
    memcpy(fallback + length, " {n}", 4);
    if (fallback[0] >= 'a' && fallback[0] <= 'z')
    {
        fallback[0] = (char)(fallback[0] - 'a' + 'A');
    }
    made.fallback = fallback;
    const litryn_semantic_entry plain = {.kind = LITRYN_SEMANTIC_FIGURE, .figure_kind = made.kind};
    made.reset = restart_level(&r->styles, &plain, 2);
    return litryn_vector_append(&r->kinds, &made, 1);
}

static litryn_result rules_fill(rules *r, const litryn_vector *styles)
{
    const litryn_semantic_style *from = styles->data;
    for (size_t i = 0; i < styles->length; ++i)
    {
        litryn_semantic_style s = from[i];
        TRY(litryn_held_text_copy(&r->text, s.id, &s.id));
        TRY(litryn_held_text_copy(&r->text, s.kind, &s.kind));
        TRY(litryn_held_text_hold(&r->text, s.numbering.format, s.numbering.length,
                                  &s.numbering.format));
        TRY(litryn_vector_append(&r->styles, &s, 1));
    }
    const litryn_semantic_entry table = {.kind = LITRYN_SEMANTIC_TABLE};
    const litryn_semantic_entry equation = {.kind = LITRYN_SEMANTIC_EQUATION};
    r->table_reset = restart_level(&r->styles, &table, 4);
    r->equation_reset = restart_level(&r->styles, &equation, 7);
    /* Footnotes and endnotes count apart. */
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_semantic_entry note = {.kind = LITRYN_SEMANTIC_NOTE, .level = k + 1};
        r->note_reset[k] = restart_level(&r->styles, &note, (unsigned char)(5 + k));
    }
    /* A heading level's counter restarts at any heading of a lower level, or at its `reset-at:`
     * (`none`: never). */
    for (unsigned k = 0; k < 6; ++k)
    {
        const litryn_semantic_entry heading = {.kind = LITRYN_SEMANTIC_HEADING, .level = k + 1};
        r->heading_reset[k] = reset_of(&r->styles, &heading, 1);
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_rules_make(litryn_allocator a, const litryn_vector *styles,
                                         rules **out)
{
    void *memory = NULL;
    TRY(litryn_allocate(a, sizeof(rules), _Alignof(rules), &memory));
    rules *r = memory;
    *r = (rules){.allocator = a, .holders = 1};
    litryn_held_text_init(&r->text, a);
    litryn_result s = litryn_vector_init(&r->styles, a, sizeof(litryn_semantic_style),
                                         _Alignof(litryn_semantic_style));
    s = s == LITRYN_OK
            ? litryn_vector_init(&r->kinds, a, sizeof(figure_rule), _Alignof(figure_rule))
            : s;
    s = s == LITRYN_OK ? rules_fill(r, styles) : s;
    if (s != LITRYN_OK)
    {
        litryn_semantic_rules_drop(r);
        return s;
    }
    *out = r;
    return LITRYN_OK;
}

bool litryn_semantic_rules_stand(const rules *r, const litryn_vector *styles)
{
    const litryn_semantic_style *a = r->styles.data;
    const litryn_semantic_style *b = styles->data;
    bool same = r->styles.length == styles->length;
    for (size_t i = 0; same && i < styles->length; ++i)
    {
        same = a[i].base == b[i].base && a[i].command == b[i].command && a[i].level == b[i].level &&
               a[i].numbered == b[i].numbered && same_name(a[i].id, b[i].id) &&
               same_name(a[i].kind, b[i].kind) &&
               litryn_semantic_same_numbering(&a[i].numbering, &b[i].numbering);
    }
    return same;
}

/* A counter's text appended to out: as many bytes as its style spells the value with. False
 * when the style has no text for it (zero letters). */
static litryn_result counter_append(unsigned style, unsigned value, litryn_vector *out, bool *made)
{
    const size_t capacity = litryn_counter_capacity(style, value);
    if (out->length > SIZE_MAX - capacity)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(out, out->length + capacity));
    char *at = (char *)out->data + out->length;
    *made = litryn_counter_text(style, value, at, capacity);
    out->length += *made ? strlen(at) : 0;
    return LITRYN_OK;
}

/* A label from a format (or `fallback` without one) appended to out: `value` for `{n}`, the
 * heading numbers for `{k}` and the `parent_length` bytes of `parent` for `{p}`, held apart from
 * out. span is where the number stands in what it appended: from its first placeholder to the end
 * of its last. A counter with no text for its value leaves out as it was. */
static litryn_result render(const litryn_semantic_numbering *n, const char *fallback,
                            unsigned value, const counters *c, const char *parent,
                            size_t parent_length, litryn_vector *out, size_t span[2])
{
    const char *format = n->length ? n->format : fallback;
    const size_t length = n->length ? n->length : strlen(fallback);
    const size_t start = out->length;
    bool set = false;
    span[0] = span[1] = 0;
    for (size_t at = 0; at < length;)
    {
        char what = 0;
        unsigned char style = 0;
        const size_t taken = litryn_counter_placeholder(format, length, at, &what, &style);
        const size_t before = out->length;
        if (!taken || what == '{' || what == '}' || what == 't')
        {
            /* Text, a literal brace, or `{tab}`'s tab, which the label's text sets at its
             * element's next tab stop (LANGUAGE §8). */
            TRY(litryn_vector_append(out, !taken ? format + at : what == 't' ? "\t" : &what, 1));
            at += taken ? taken : 1;
            continue;
        }
        at += taken;
        bool made = true;
        if (what == 'p')
        {
            TRY(parent_length ? litryn_vector_append(out, parent, parent_length) : LITRYN_OK);
        }
        else if (what == 'n')
        {
            TRY(counter_append(n->length ? style : n->style, value, out, &made));
        }
        else if (what >= '1' && what <= '6')
        {
            const unsigned level = (unsigned)(what - '1');
            const unsigned char own = c->styles[level];
            TRY(counter_append(own ? own : LITRYN_COUNTER_ARABIC, c->headings[level], out, &made));
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!made)
        {
            out->length = start;
            span[0] = span[1] = 0;
            return LITRYN_OK;
        }
        span[0] = set ? span[0] : before - start;
        span[1] = out->length - start;
        set = true;
    }
    return LITRYN_OK;
}

/* A heading's default label appended to out: the numbers of its level and those above it, joined
 * by dots, from the first level with a number ("{1}.{2}.{n}"). Nothing when a number has no
 * text. */
static litryn_result heading_label(const counters *c, unsigned level, litryn_vector *out)
{
    const size_t start = out->length;
    bool started = false;
    for (unsigned i = 0; i < level; ++i)
    {
        if (!started && !c->headings[i])
        {
            continue;
        }
        bool made = true;
        TRY(started ? litryn_vector_append(out, ".", 1) : LITRYN_OK);
        TRY(counter_append(c->styles[i] ? c->styles[i] : LITRYN_COUNTER_ARABIC, c->headings[i], out,
                           &made));
        if (!made)
        {
            out->length = start;
            return LITRYN_OK;
        }
        started = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_work_init(work *w, litryn_allocator a)
{
    *w = (work){.allocator = a};
#define INIT(field, type) TRY(litryn_vector_init(&w->field, a, sizeof(type), _Alignof(type)))
    INIT(entries, litryn_semantic_entry);
    INIT(issues, litryn_semantic_issue);
    INIT(references, litryn_semantic_reference);
    INIT(empty_bodies, litryn_authored_origin);
    INIT(bylines, litryn_semantic_byline);
    INIT(names, char);
    INIT(places, size_t);
    INIT(numbers, size_t);
    INIT(text, char);
    INIT(parent, char);
    INIT(order, source);
    INIT(ends, source);
    INIT(feet, source);
#undef INIT
    return LITRYN_OK;
}

void litryn_semantic_work_destroy(work *w)
{
    litryn_vector *all[] = {&w->entries, &w->issues, &w->references, &w->empty_bodies, &w->bylines,
                            &w->names,   &w->places, &w->numbers,    &w->text,         &w->parent,
                            &w->order,   &w->ends,   &w->feet};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
    {
        litryn_vector_destroy(all[i]);
    }
    if (w->now)
    {
        litryn_deallocate(w->allocator, w->now, w->handed, _Alignof(counters));
        w->now = NULL;
    }
}

litryn_result litryn_semantic_work_rules(work *w, const rules *r)
{
    if (w->now)
    {
        litryn_deallocate(w->allocator, w->now, w->handed, _Alignof(counters));
        w->now = NULL;
    }
    if (r->kinds.length > (SIZE_MAX - sizeof(counters)) / sizeof(unsigned))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    w->rules = r;
    w->handed = sizeof(counters) + r->kinds.length * sizeof(unsigned);
    void *memory = NULL;
    TRY(litryn_allocate(w->allocator, w->handed, _Alignof(counters), &memory));
    w->now = memory;
    memset(w->now, 0, w->handed);
    return LITRYN_OK;
}

void litryn_semantic_work_handed(work *w, const void *prefix)
{
    if (prefix)
    {
        memcpy(w->now, prefix, w->handed);
    }
    else
    {
        memset(w->now, 0, w->handed);
    }
}

/* The working storage empty, for the next piece. */
static void piece_clear(work *w)
{
    litryn_vector *all[] = {&w->entries, &w->issues, &w->references, &w->empty_bodies,
                            &w->bylines, &w->places, &w->numbers,    &w->text};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
    {
        all[i]->length = 0;
    }
    w->open = w->named = false;
}

/* What a call in story `story` of the graph is by its name. */
static litryn_semantic_name name_of(const litryn_semantic_names *names, size_t story,
                                    const litryn_semantic_call *call)
{
    return named(call->name) && names->read ? names->read(names->context, story, call->name)
                                            : LITRYN_SEMANTIC_NAME_SHOWN;
}

bool litryn_semantic_unread(const litryn_semantic_names *names, size_t story,
                            const litryn_semantic_facts *f, const litryn_semantic_note *n)
{
    const litryn_semantic_call *calls = f->calls;
    for (size_t k = 0; !n->begun && k < f->item.calls; ++k)
    {
        if (n->entry >= calls[k].first.entries && n->entry < calls[k].end.entries &&
            name_of(names, story, calls + k) != LITRYN_SEMANTIC_NAME_TEXT)
        {
            return true;
        }
    }
    return false;
}

/* Whether one of the calls [from, to) of `f` makes text, none that is written in one that makes
 * none among them. */
static bool any_text(const litryn_semantic_names *names, size_t story,
                     const litryn_semantic_facts *f, size_t from, size_t to)
{
    const litryn_semantic_call *calls = f->calls;
    bool any = false;
    for (size_t k = from; !any && k < to; k = calls[k].end.calls)
    {
        any = name_of(names, story, calls + k) == LITRYN_SEMANTIC_NAME_TEXT;
    }
    return any;
}

bool litryn_semantic_facts_open(const litryn_semantic_facts *f, const litryn_semantic_names *names,
                                size_t story)
{
    const litryn_semantic_note *notes = f->notes;
    const bool bytes = f->of.unit.at.bytes;
    bool open = !bytes && (f->deep || any_text(names, story, f, 0, f->item.calls));
    for (size_t k = 0; !bytes && !open && k < f->note_count; ++k)
    {
        open = !litryn_semantic_unread(names, story, f, notes + k) &&
               any_text(names, story, f, notes[k].first.calls, notes[k].end.calls);
    }
    return open;
}

/* The records [from, to), none of them in a call that makes no text, of the source's own. */
static litryn_result enter_kept(work *w, const source *s, litryn_semantic_mark from,
                                litryn_semantic_mark to)
{
    const litryn_semantic_facts *f = s->facts;
    const litryn_semantic_story *story = &w->request->stories[s->story];
    for (size_t i = from.entries; i < to.entries; ++i)
    {
        litryn_semantic_entry e = f->entries[i];
        /* A footnote needs the column of its reference. Repeated text
         * has no such column. Without an entry it stands in at its call,
         * for generated and written notes alike (LANGUAGE §8). */
        const bool refused = story->repeated && e.kind == LITRYN_SEMANTIC_NOTE && e.level == 1;
        const size_t place = refused ? SIZE_MAX : w->entries.length;
        TRY(litryn_vector_append(&w->places, &place, 1));
        if (refused)
        {
            continue;
        }
        if (e.parent != SIZE_MAX && e.parent < s->from.entries)
        {
            const litryn_semantic_entry *of = f->entries + e.parent;
            e.parent = SIZE_MAX; /* In a piece before this one. */
            e.owner = litryn_semantic_element(of->node, of->made);
        }
        else if (e.parent != SIZE_MAX)
        {
            e.parent = ((const size_t *)w->places.data)[e.parent - s->from.entries];
        }
        e.item = f->of.unit.item;
        e.story = story->story;
        e.reading = story->reading;
        e.non_printing = story->non_printing;
        TRY(litryn_vector_append(&w->entries, &e, 1));
    }
    for (size_t i = from.issues; i < to.issues; ++i)
    {
        TRY(litryn_vector_append(&w->issues, &f->issues[i].issue, 1));
    }
    for (size_t i = from.references; i < to.references; ++i)
    {
        litryn_semantic_reference ref = f->references[i];
        ref.item = f->of.unit.item;
        ref.story = story->story;
        TRY(litryn_vector_append(&w->references, &ref, 1));
    }
    for (size_t i = from.empty_bodies; i < to.empty_bodies; ++i)
    {
        TRY(litryn_vector_append(&w->empty_bodies, &f->empty_bodies[i].in_item, 1));
    }
    if (to.bylines > from.bylines && story->reading && !story->non_printing)
    {
        TRY(litryn_vector_append(&w->bylines, f->bylines + from.bylines,
                                 to.bylines - from.bylines));
    }
    return LITRYN_OK;
}

/* The source's records without what a call that makes no text is written with. */
static litryn_result piece_enter(work *w, const source *s)
{
    const litryn_semantic_call *calls = s->facts->calls;
    const litryn_semantic_names *names = &w->request->names;
    const size_t story = w->request->stories[s->story].story;
    const size_t nowhere = SIZE_MAX;
    litryn_semantic_mark from = s->from;
    w->open = w->named = part_begins(s) && s->facts->deep;
    for (size_t k = s->from.calls; k < s->to.calls; ++k)
    {
        if (k < from.calls)
        {
            continue; /* Written in one that makes no text. */
        }
        const litryn_semantic_name name = name_of(names, story, calls + k);
        w->named |= name != LITRYN_SEMANTIC_NAME_DRAWN;
        if (name == LITRYN_SEMANTIC_NAME_TEXT)
        {
            w->open = true;
            continue;
        }
        TRY(enter_kept(w, s, from, calls[k].first));
        for (size_t i = calls[k].first.entries; i < calls[k].end.entries; ++i)
        {
            TRY(litryn_vector_append(&w->places, &nowhere, 1));
        }
        from = calls[k].end;
    }
    return enter_kept(w, s, from, s->to);
}

/* The label rendered from `from` on in the text is entry `i`'s: NUL-ended, or none. */
static litryn_result label_end(work *w, size_t i, size_t from, const size_t span[2])
{
    litryn_semantic_entry *e = (litryn_semantic_entry *)w->entries.data + i;
    const bool any = w->text.length > from;
    e->number_start = any ? span[0] : 0;
    e->number_end = any ? span[1] : 0;
    ((size_t *)w->numbers.data)[i] = from;
    return litryn_vector_append(&w->text, "", 1);
}

/* A numbered heading: its own number, and the restarts it brings. */
static litryn_result number_heading(work *w, size_t i, const litryn_semantic_numbering *n)
{
    const rules *r = w->rules;
    counters *c = w->now;
    const litryn_semantic_entry *e = (const litryn_semantic_entry *)w->entries.data + i;
    const unsigned level = e->level;
    c->headings[level - 1] = e->start ? e->start : next_count(c->headings[level - 1]);
    c->styles[level - 1] = n->style;
    for (unsigned k = level; k < 6; ++k)
    {
        const unsigned char reset = r->heading_reset[k];
        if (reset != LITRYN_SEMANTIC_RESET_NONE && (!reset || level <= reset))
        {
            c->headings[k] = 0;
        }
    }
    const figure_rule *kinds = r->kinds.data;
    for (size_t k = 0; k < r->kinds.length; ++k)
    {
        c->kinds[k] = kinds[k].reset && level <= kinds[k].reset ? 0 : c->kinds[k];
    }
    c->tables = r->table_reset && level <= r->table_reset ? 0 : c->tables;
    c->equations = r->equation_reset && level <= r->equation_reset ? 0 : c->equations;
    for (unsigned k = 0; k < 2; ++k)
    {
        c->notes[k] = r->note_reset[k] && level <= r->note_reset[k] ? 0 : c->notes[k];
    }
    const size_t from = w->text.length;
    size_t span[2] = {0, 0};
    TRY(n->length ? render(n, "", c->headings[level - 1], c, NULL, 0, &w->text, span)
                  : heading_label(c, level, &w->text));
    /* The default label is numbers and dots only: all of it is the number. */
    span[1] = n->length ? span[1] : w->text.length - from;
    return label_end(w, i, from, span);
}

/* A label the counter `value` gives entry `i`. */
static litryn_result number_counted(work *w, size_t i, const litryn_semantic_numbering *n,
                                    const char *fallback, unsigned *value)
{
    const litryn_semantic_entry *e = (const litryn_semantic_entry *)w->entries.data + i;
    *value = e->start ? e->start : next_count(*value);
    const size_t from = w->text.length;
    size_t span[2] = {0, 0};
    TRY(render(n, fallback, *value, w->now, NULL, 0, &w->text, span));
    return label_end(w, i, from, span);
}

/* The label entry `i` has by now. */
static const char *label_so_far(const work *w, size_t i)
{
    const size_t at = ((const size_t *)w->numbers.data)[i];
    return at == SIZE_MAX ? ((const litryn_semantic_entry *)w->entries.data)[i].number
                          : (const char *)w->text.data + at;
}

/* The place of item `element` among those open in `round`, their count for none. */
static size_t open_place(const enclosure *round, litryn_u64 element)
{
    size_t i = 0;
    for (; i < round->count && round->items[i].element != element; ++i)
    {
    }
    return i;
}

/* The label of item `element`, open round the piece; NULL for none. */
static const char *label_round(const work *w, litryn_u64 element)
{
    const char *label = NULL;
    for (const enclosure *r = element ? w->now->round : NULL; r && !label; r = r->outer)
    {
        const size_t i = open_place(r, element);
        label = i < r->count ? r->items[i].label : NULL;
    }
    return label;
}

/* A numbered item: its list's numbering, its level's by default; `{p}` its parent's label. */
static litryn_result number_item(work *w, size_t i)
{
    const litryn_semantic_entry *entries = w->entries.data;
    const litryn_semantic_entry *e = entries + i;
    litryn_semantic_numbering n = numbering_of(&w->rules->styles, e, 3);
    n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
    w->parent.length = 0;
    const char *label = e->parent < i ? label_so_far(w, e->parent) : label_round(w, e->owner);
    TRY(named(label) ? litryn_vector_append(&w->parent, label, strlen(label)) : LITRYN_OK);
    const size_t from = w->text.length;
    size_t span[2] = {0, 0};
    if (n.style != LITRYN_COUNTER_NONE)
    {
        TRY(render(&n, n.length ? "" : "{n}.", e->value, w->now, w->parent.data, w->parent.length,
                   &w->text, span));
    }
    return label_end(w, i, from, span);
}

/* Entry `i` numbered after those before it (LANGUAGE §8). */
static litryn_result number_entry(work *w, size_t i, bool counted)
{
    const litryn_vector *styles = &w->rules->styles;
    litryn_semantic_entry *e = (litryn_semantic_entry *)w->entries.data + i;
    counters *c = w->now;
    if (e->kind != LITRYN_SEMANTIC_ITEM || !e->number)
    {
        e->number = "";
        e->number_start = e->number_end = 0;
    }
    e->unmarked = false;
    if (e->awaits)
    {
        TRY(w->list && w->list->list ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_semantic_list_item(&w->list->list->of.list, &w->next, e);
    }
    if (e->kind == LITRYN_SEMANTIC_HEADING)
    {
        /* Headings are unnumbered unless a numbering says otherwise. */
        const litryn_semantic_numbering n = numbering_of(styles, e, 1);
        e->numbered = n.style && n.style != LITRYN_COUNTER_NONE;
        return e->numbered && counted && e->level >= 1 && e->level <= 6 ? number_heading(w, i, &n)
                                                                        : LITRYN_OK;
    }
    if (e->kind == LITRYN_SEMANTIC_FIGURE)
    {
        /* Figures are numbered unless `numbering: none`: "Figure {n}", each kind apart. */
        litryn_semantic_numbering n = numbering_of(styles, e, 2);
        n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
        e->numbered = n.style != LITRYN_COUNTER_NONE;
        if (!e->numbered || !counted)
        {
            return LITRYN_OK;
        }
        const size_t kind = litryn_semantic_rules_figure(w->rules, e->figure_kind);
        if (kind == SIZE_MAX)
        {
            w->unknown_kind = true;
            return LITRYN_OK;
        }
        const figure_rule *rule = (const figure_rule *)w->rules->kinds.data + kind;
        return number_counted(w, i, &n, rule->fallback, &c->kinds[kind]);
    }
    if (e->kind == LITRYN_SEMANTIC_TABLE)
    {
        /* Tables are numbered by themselves unless `numbering: none`: "Table {n}". */
        litryn_semantic_numbering n = numbering_of(styles, e, 4);
        n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
        e->numbered = n.style != LITRYN_COUNTER_NONE;
        return e->numbered && counted ? number_counted(w, i, &n, "Table {n}", &c->tables)
                                      : LITRYN_OK;
    }
    if (e->kind == LITRYN_SEMANTIC_EQUATION)
    {
        /* Equations are numbered only when asked: "({n})". */
        litryn_semantic_numbering n = numbering_of(styles, e, 7);
        n.style = n.style ? n.style : LITRYN_COUNTER_NONE;
        e->numbered = n.style != LITRYN_COUNTER_NONE;
        return e->numbered && counted ? number_counted(w, i, &n, "({n})", &c->equations)
                                      : LITRYN_OK;
    }
    if (e->kind == LITRYN_SEMANTIC_NOTE && (e->level == 1 || e->level == 2))
    {
        /* Notes are numbered unless `numbering: none`: "{n}". A footnote is always: one with
         * `numbering: none` is a problem, numbered as by default. */
        const unsigned k = e->level - 1;
        litryn_semantic_numbering n = numbering_of(styles, e, (unsigned char)(5 + k));
        if (!k && n.style == LITRYN_COUNTER_NONE)
        {
            e->unmarked = counted;
            n = (litryn_semantic_numbering){0};
        }
        n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
        e->numbered = n.style != LITRYN_COUNTER_NONE;
        return e->numbered && counted ? number_counted(w, i, &n, "{n}", &c->notes[k]) : LITRYN_OK;
    }
    return e->kind == LITRYN_SEMANTIC_ITEM && e->numbered ? number_item(w, i) : LITRYN_OK;
}

static bool node_before(const void *context, size_t a, size_t b)
{
    const litryn_semantic_entry *entries = context;
    return entry_before(&entries[a], &entries[b]);
}

void litryn_semantic_piece_hold(void *user, const void *record)
{
    (void)user;
    ++((piece *)record)->holders;
}

static void enclosure_drop(const enclosure *r)
{
    enclosure *held = (enclosure *)r;
    while (held && !--held->holders)
    {
        enclosure *const outer = (enclosure *)held->outer;
        litryn_semantic_facts_drop(held->list);
        litryn_deallocate(held->allocator, held, held->bytes, _Alignof(max_align_t));
        held = outer;
    }
}

void litryn_semantic_piece_drop(void *user, const void *record)
{
    (void)user;
    piece *p = (piece *)record;
    if (p && !--p->holders)
    {
        litryn_semantic_facts_drop(p->from.facts);
        enclosure_drop(p->round);
        litryn_deallocate(p->allocator, p, p->bytes, _Alignof(max_align_t));
    }
}

/* Whether `a` and `b` say the same of the item they are in. */
static bool enclosure_like(const enclosure *a, const enclosure *b)
{
    bool same =
        a->next == b->next && a->count == b->count && !a->list == !b->list &&
        (a->list == b->list || litryn_semantic_same_list(&a->list->of.list, &b->list->of.list));
    for (size_t i = 0; same && i < a->count; ++i)
    {
        same = a->items[i].element == b->items[i].element &&
               !strcmp(a->items[i].label, b->items[i].label);
    }
    return same;
}

bool litryn_semantic_enclosure_same(const enclosure *a, const enclosure *b)
{
    for (; a != b && a && b && enclosure_like(a, b); a = a->outer, b = b->outer)
    {
    }
    return a == b;
}

/* The items open where the piece breaks off, innermost first (open_item), appended to `out`: from
 * the one its end or its \\endnotes stands in out to the first in its item. */
static litryn_result items_open(const work *w, const source *s, litryn_vector *out)
{
    const litryn_semantic_entry *entries = w->entries.data;
    const size_t count = w->entries.length;
    size_t at = SIZE_MAX;
    litryn_u64 element = 0;
    if (s->collector)
    {
        at = count ? entries[count - 1].parent : SIZE_MAX;
        element = count ? entries[count - 1].owner : 0;
    }
    else
    {
        const litryn_semantic_stretch *of = &s->facts->of;
        const litryn_authored_handle item = s->body ? of->within.item : of->item;
        element = litryn_semantic_element(item, (litryn_semantic_made){0});
        for (size_t i = count; element && at == SIZE_MAX && i-- > 0;)
        {
            at = litryn_authored_handle_equal(entries[i].node, item) ? i : at;
        }
    }
    while (at != SIZE_MAX)
    {
        const open_item item = {litryn_semantic_element(entries[at].node, entries[at].made),
                                label_so_far(w, at)};
        TRY(litryn_vector_append(out, &item, 1));
        element = entries[at].owner;
        at = entries[at].parent;
    }
    const enclosure *before = s->resumes && element ? w->now->round : NULL;
    const size_t from = before ? open_place(before, element) : 0;
    return before && from < before->count
               ? litryn_vector_append(out, before->items + from, before->count - from)
               : LITRYN_OK;
}

/* What is round where the piece breaks off, held once, `open` (open_item) the items open there. */
static litryn_result enclosure_make(const work *w, const source *s, const litryn_vector *open,
                                    enclosure **out)
{
    const litryn_semantic_stretch *of = &s->facts->of;
    /* The body it breaks off at stands in the text this piece is of: the item's, or a note's. */
    const bool holds = !s->collector && s->body == of->within.note;
    const open_item *items = open->data;
    size_t total = sizeof(enclosure);
    size_t bytes = 0;
    bool fits = true;
    for (size_t i = 0; fits && i < open->length; ++i)
    {
        const size_t length = strlen(items[i].label) + 1;
        fits = length <= SIZE_MAX - bytes;
        bytes += length;
    }
    const size_t at =
        litryn_record_room(&total, open->length, sizeof(open_item), _Alignof(open_item), &fits);
    const size_t labels = litryn_record_room(&total, bytes, 1, 1, &fits);
    void *memory = NULL;
    TRY(fits ? LITRYN_OK : LITRYN_ERROR_OVERFLOW);
    TRY(litryn_allocate(w->allocator, total, _Alignof(max_align_t), &memory));
    unsigned char *base = memory;
    open_item *placed = (open_item *)(void *)(base + at);
    char *label = (char *)base + labels;
    for (size_t i = 0; i < open->length; ++i)
    {
        const size_t length = strlen(items[i].label) + 1;
        placed[i] = (open_item){items[i].element, label};
        memcpy(label, items[i].label, length);
        label += length;
    }
    enclosure *r = memory;
    *r = (enclosure){.allocator = w->allocator,
                     .holders = 1,
                     .bytes = total,
                     .outer = w->list,
                     .next = w->next,
                     .count = open->length,
                     .items = placed,
                     .list = holds && of->within.listed ? s->facts : NULL};
    if (r->outer)
    {
        ++((enclosure *)r->outer)->holders;
    }
    if (r->list)
    {
        litryn_semantic_facts_hold(r->list);
    }
    *out = r;
    return LITRYN_OK;
}

/* The same, or the last index's where the piece of this name had one that says it. */
static litryn_result enclosure_of(const work *w, const source *s, const enclosure **out)
{
    litryn_vector open;
    TRY(litryn_vector_init(&open, w->allocator, sizeof(open_item), _Alignof(open_item)));
    enclosure *made = NULL;
    litryn_result r = items_open(w, s, &open);
    r = r == LITRYN_OK ? enclosure_make(w, s, &open, &made) : r;
    litryn_vector_destroy(&open);
    TRY(r);
    litryn_driver_reader reader = {0};
    const size_t at = w->last ? litryn_driver_sequence_named(w->last, s->identity) : SIZE_MAX;
    const enclosure *was = at == SIZE_MAX ? NULL : piece_at(w->last, &reader, at)->round;
    if (was && was->outer == made->outer && enclosure_like(was, made))
    {
        ++((enclosure *)was)->holders;
        enclosure_drop(made);
        *out = was;
        return LITRYN_OK;
    }
    *out = made;
    return LITRYN_OK;
}

/* The records in the working storage as one immutable piece, held once, which takes `round` over
 * where it is made. */
static litryn_result piece_seal(const work *w, const source *from, const enclosure *round,
                                piece **out)
{
    size_t total = sizeof(piece);
    bool fits = true;
#define ROOM(count, type) litryn_record_room(&total, count, sizeof(type), _Alignof(type), &fits)
    const size_t entries = ROOM(w->entries.length, litryn_semantic_entry);
    const size_t issues = ROOM(w->issues.length, litryn_semantic_issue);
    const size_t references = ROOM(w->references.length, litryn_semantic_reference);
    const size_t empty = ROOM(w->empty_bodies.length, litryn_authored_origin);
    const size_t bylines = ROOM(w->bylines.length, litryn_semantic_byline);
    const size_t by_node = ROOM(w->entries.length, size_t);
    const size_t text = ROOM(w->text.length, char);
#undef ROOM
    if (!fits)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *memory = NULL;
    TRY(litryn_allocate(w->allocator, total, _Alignof(max_align_t), &memory));
    unsigned char *base = memory;
    piece *p = memory;
    *p = (piece){.allocator = w->allocator,
                 .holders = 1,
                 .bytes = total,
                 .from = *from,
                 .round = round,
                 .entry_count = w->entries.length,
                 .issue_count = w->issues.length,
                 .reference_count = w->references.length,
                 .empty_count = w->empty_bodies.length,
                 .byline_count = w->bylines.length};
    if (from->facts)
    {
        litryn_semantic_facts_hold(from->facts);
    }

    const struct
    {
        const litryn_vector *all;
        size_t at, size;
    } parts[] = {{&w->entries, entries, sizeof(litryn_semantic_entry)},
                 {&w->issues, issues, sizeof(litryn_semantic_issue)},
                 {&w->references, references, sizeof(litryn_semantic_reference)},
                 {&w->empty_bodies, empty, sizeof(litryn_authored_origin)},
                 {&w->bylines, bylines, sizeof(litryn_semantic_byline)},
                 {&w->text, text, 1}};

    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); ++i)
    {
        if (parts[i].all->length)
        {
            memcpy(base + parts[i].at, parts[i].all->data, parts[i].all->length * parts[i].size);
        }
    }
    litryn_semantic_entry *e = (litryn_semantic_entry *)(void *)(base + entries);
    size_t *order = (size_t *)(void *)(base + by_node);
    const size_t *numbers = w->numbers.data;
    const bool first = part_begins(from);
    p->flags = (w->issues.length ? HAS_ISSUE : 0) | (w->references.length ? HAS_REFERENCE : 0) |
               (w->empty_bodies.length ? HAS_EMPTY : 0) | (w->bylines.length ? HAS_BYLINE : 0) |
               (w->open ? HAS_OPEN : 0) | (w->named ? HAS_NAME : 0) |
               (first && from->facts->drawn_count ? HAS_DRAWING : 0) |
               (first && from->facts->refers ? HAS_REFER : 0) |
               (first && from->facts->stopped_count ? HAS_STOPPED : 0);
    for (size_t i = 0; i < p->entry_count; ++i)
    {
        e[i].number = numbers[i] == SIZE_MAX ? e[i].number : (const char *)base + text + numbers[i];
        order[i] = i;
        p->flags |= HAS(e[i].kind) | (named(e[i].label) ? HAS_LABEL : 0) |
                    (e[i].pictureless ? HAS_PICTURELESS : 0) | (e[i].unmarked ? HAS_UNMARKED : 0);
    }
    if (p->entry_count > 1)
    {
        litryn_semantic_sort_places(order, p->entry_count, e, node_before);
    }
    p->entries = e;
    p->by_node = order;
    p->issues = (const litryn_semantic_issue *)(const void *)(base + issues);
    p->references = (const litryn_semantic_reference *)(const void *)(base + references);
    p->empty_bodies = (const litryn_authored_origin *)(const void *)(base + empty);
    p->bylines = (const litryn_semantic_byline *)(const void *)(base + bylines);
    *out = p;
    return LITRYN_OK;
}

/* The entries in the working storage numbered and, with the rest of it, appended to `b` as the
 * piece `from`, handing on where the counters then are. */
static litryn_result piece_place(work *w, const source *from, litryn_driver_build *b)
{
    const litryn_semantic_story *story = w->request->stories + from->story;
    const size_t kept = SIZE_MAX;
    for (size_t i = 0; i < w->entries.length; ++i)
    {
        TRY(litryn_vector_append(&w->numbers, &kept, 1));
    }
    for (size_t i = 0; i < w->entries.length && !w->unknown_kind; ++i)
    {
        TRY(number_entry(w, i, story->reading || story->repeated));
    }
    if (w->unknown_kind)
    {
        return LITRYN_OK;
    }
    const enclosure *round = NULL;
    TRY(from->breaks ? enclosure_of(w, from, &round) : LITRYN_OK);
    piece *p = NULL;
    litryn_result r = piece_seal(w, from, round, &p);
    if (r != LITRYN_OK)
    {
        enclosure_drop(round);
        return r;
    }
    w->now->round = round ? round : w->list;
    w->now->next = !round ? w->next : round->list ? round->list->of.list.start : 0;
    const size_t count[LITRYN_DRIVER_SPACES] = {[COUNT_ENTRIES] = p->entry_count,
                                                [COUNT_ITEMS] = part_begins(from),
                                                [COUNT_FEET] = from->feet,
                                                [COUNT_ENDS] = from->ends,
                                                [COUNT_COLLECTORS] = from->collector};
    w->made = litryn_stage_sum(w->made, p->entry_count);
    r = litryn_driver_build_chunk(b, from->identity, count, w->now);
    r = r == LITRYN_OK ? litryn_driver_build_flags(b, p->flags) : r;
    r = r == LITRYN_OK ? litryn_driver_build_record(b, p) : r;
    litryn_semantic_piece_drop(NULL, p);
    return r;
}

litryn_result litryn_semantic_piece_make(work *w, const source *s, litryn_driver_build *b)
{
    piece_clear(w);
    if (w->unknown_kind)
    {
        return LITRYN_OK; /* What the piece before hands on is not known: all are made again. */
    }
    /* The end piece hands the next story its initial counters. A changed
     * counter in this story must stop here if the next one starts afresh. */
    if (!s->facts && s->story + 1 < w->request->count && w->request->stories[s->story + 1].repeated)
    {
        litryn_semantic_work_handed(w, NULL);
    }
    const enclosure *round = w->now->round;
    TRY(s->resumes && !round ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK);
    w->list = s->resumes ? round->outer : round;
    w->next = s->resumes ? round->next : w->now->next;
    TRY(s->facts ? piece_enter(w, s) : LITRYN_OK);
    return piece_place(w, s, b);
}
