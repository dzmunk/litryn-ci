/* The pieces of the numbered semantic index: how each kind of element is numbered by its styles,
 * and one item's records made into a piece, which counts its own. */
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
    e->set = list->numbered;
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

/* The place of a figure kind among the rules', counted by them from now on: a kind no figure had
 * before moves no other's. */
static litryn_result rules_kind(rules *r, const char *kind, size_t *out)
{
    *out = litryn_semantic_rules_figure(r, kind);
    if (*out != SIZE_MAX)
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
    *out = r->kinds.length;
    return *out < UINT32_MAX ? litryn_vector_append(&r->kinds, &made, 1) : LITRYN_ERROR_OVERFLOW;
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

/* Whether a heading of level `level` begins a count again that does so at those of level `at` and
 * lower ones; zero: at none. */
static bool begins_again(unsigned at, unsigned level)
{
    return at && level <= at;
}

bool litryn_semantic_restarts(const rules *r, litryn_u64 what, unsigned level)
{
    const litryn_u32 which = (litryn_u32)what;
    switch (counted_of(what))
    {
        case COUNTED_HEADINGS:
        {
            const unsigned char reset = r->heading_reset[which - 1];
            return level < which && reset != LITRYN_SEMANTIC_RESET_NONE &&
                   begins_again(reset ? reset : 6u, level);
        }
        case COUNTED_FIGURES:
            return begins_again(((const figure_rule *)r->kinds.data)[which].reset, level);
        case COUNTED_TABLES:
            return begins_again(r->table_reset, level);
        case COUNTED_EQUATIONS:
            return begins_again(r->equation_reset, level);
        case COUNTED_NOTES:
            return begins_again(r->note_reset[which], level);
        case COUNTED_ITEMS:
            break;
    }
    return false;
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
    INIT(tallies, tally);
    INIT(order, source);
    INIT(ends, source);
    INIT(feet, source);
#undef INIT
    return LITRYN_OK;
}

void litryn_semantic_work_destroy(work *w)
{
    litryn_vector *all[] = {&w->entries, &w->issues, &w->references, &w->empty_bodies,
                            &w->bylines, &w->names,  &w->places,     &w->tallies,
                            &w->order,   &w->ends,   &w->feet};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
    {
        litryn_vector_destroy(all[i]);
    }
}

/* The working storage empty, for the next piece. */
static void piece_clear(work *w)
{
    litryn_vector *all[] = {&w->entries, &w->issues, &w->references, &w->empty_bodies,
                            &w->bylines, &w->places, &w->tallies};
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

/* The source's records without what a call that makes no text is written with. No call is run in
 * what stands as its bytes (litryn_semantic_facts_open). */
static litryn_result piece_enter(work *w, const source *s)
{
    const litryn_semantic_call *calls = s->facts->calls;
    const litryn_semantic_names *names = &w->request->names;
    const size_t story = w->request->stories[s->story].story;
    const size_t nowhere = SIZE_MAX;
    litryn_semantic_mark from = s->from;
    const bool runs = !s->facts->of.unit.at.bytes;
    w->named = part_begins(s) && s->facts->deep;
    w->open = runs && w->named;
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
            w->open = runs;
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

/* What the piece counts of `what` by now, begun again where a heading in it did. */
static litryn_result tally_of(work *w, litryn_u64 what, tally **out)
{
    tally *all = w->tallies.data;
    tally made = {.what = what};
    for (size_t i = 0; i < w->tallies.length; ++i)
    {
        if (all[i].what == what)
        {
            *out = all + i;
            return LITRYN_OK;
        }
        made.set = made.set || (counted_of(all[i].what) == COUNTED_HEADINGS &&
                                litryn_semantic_restarts(w->rules, what, (litryn_u32)all[i].what));
    }
    TRY(litryn_vector_append(&w->tallies, &made, 1));
    *out = (tally *)w->tallies.data + w->tallies.length - 1;
    return LITRYN_OK;
}

/* An entry that `what` counts, its number the next or its own `start:`. */
static litryn_result count_entry(work *w, litryn_semantic_entry *e, litryn_u64 what)
{
    tally *t = NULL;
    TRY(tally_of(w, what, &t));
    TRY(t->many == UINT_MAX ? LITRYN_ERROR_OVERFLOW : LITRYN_OK);
    ++t->many;
    t->value = e->start ? e->start : next_count(t->value);
    t->set = t->set || e->start;
    t->started = t->started || e->start;
    e->value = t->value;
    e->set = t->set;
    return LITRYN_OK;
}

/* A numbered heading: its own number, and the restarts it brings. */
static litryn_result count_heading(work *w, litryn_semantic_entry *e)
{
    TRY(count_entry(w, e, counted_what(COUNTED_HEADINGS, e->level)));
    tally *all = w->tallies.data;
    for (size_t i = 0; i < w->tallies.length; ++i)
    {
        if (litryn_semantic_restarts(w->rules, all[i].what, e->level))
        {
            all[i].value = 0;
            all[i].set = true;
        }
    }
    return LITRYN_OK;
}

/* An item takes what its list gives it, where that is another part's, and its place among those of
 * the piece. */
static litryn_result count_item(work *w, litryn_semantic_entry *e)
{
    const litryn_semantic_facts *list = w->list ? w->list->list : NULL;
    TRY(list ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
    unsigned next = 0;
    litryn_semantic_list_item(&list->of.list, &next, e);
    return e->numbered ? count_entry(w, e, counted_what(COUNTED_ITEMS, list->of.inner.index))
                       : LITRYN_OK;
}

/* The numbering that applies to an entry: `otherwise` where nothing says how it is numbered. */
static void take_numbering(const work *w, litryn_semantic_entry *e, unsigned char command,
                           unsigned char otherwise)
{
    e->numbering = numbering_of(&w->rules->styles, e, command);
    e->numbering.style = e->numbering.style ? e->numbering.style : otherwise;
    e->numbered = e->numbering.style != LITRYN_COUNTER_NONE;
}

/* An entry counted after those before it (LANGUAGE §8), where its text is `counted`. */
static litryn_result number_entry(work *w, litryn_semantic_entry *e, bool counted)
{
    e->unmarked = false;
    switch (e->kind)
    {
        case LITRYN_SEMANTIC_ITEM:
        {
            TRY(e->awaits ? count_item(w, e) : LITRYN_OK);
            /* A numbered item: its list's numbering, its level's by default. */
            const bool numbered = e->numbered;
            if (numbered)
            {
                take_numbering(w, e, 3, LITRYN_COUNTER_ARABIC);
            }
            e->numbered = numbered;
            return LITRYN_OK;
        }
        case LITRYN_SEMANTIC_HEADING:
            /* Headings are unnumbered unless a numbering says otherwise. */
            take_numbering(w, e, 1, LITRYN_COUNTER_NONE);
            return e->numbered && counted && e->level >= 1 && e->level <= 6 ? count_heading(w, e)
                                                                            : LITRYN_OK;
        case LITRYN_SEMANTIC_FIGURE:
        {
            /* Figures are numbered unless `numbering: none`: "Figure {n}", each kind apart. */
            take_numbering(w, e, 2, LITRYN_COUNTER_ARABIC);
            size_t kind = 0;
            const bool counts = e->numbered && counted;
            TRY(counts ? rules_kind(w->rules, e->figure_kind, &kind) : LITRYN_OK);
            return counts ? count_entry(w, e, counted_what(COUNTED_FIGURES, (litryn_u32)kind))
                          : LITRYN_OK;
        }
        case LITRYN_SEMANTIC_TABLE:
            /* Tables are numbered by themselves unless `numbering: none`: "Table {n}". */
            take_numbering(w, e, 4, LITRYN_COUNTER_ARABIC);
            return e->numbered && counted ? count_entry(w, e, counted_what(COUNTED_TABLES, 0))
                                          : LITRYN_OK;
        case LITRYN_SEMANTIC_EQUATION:
            /* Equations are numbered only when asked: "({n})". */
            take_numbering(w, e, 7, LITRYN_COUNTER_NONE);
            return e->numbered && counted ? count_entry(w, e, counted_what(COUNTED_EQUATIONS, 0))
                                          : LITRYN_OK;
        case LITRYN_SEMANTIC_NOTE:
        {
            if (e->level != 1 && e->level != 2)
            {
                return LITRYN_OK;
            }
            /* Notes are numbered unless `numbering: none`: "{n}". A footnote is always: one with
             * `numbering: none` is a problem, numbered as by default. */
            const unsigned k = e->level - 1;
            take_numbering(w, e, (unsigned char)(5 + k), LITRYN_COUNTER_ARABIC);
            if (!k && !e->numbered)
            {
                e->unmarked = counted;
                e->numbering = (litryn_semantic_numbering){.style = LITRYN_COUNTER_ARABIC};
                e->numbered = true;
            }
            return e->numbered && counted ? count_entry(w, e, counted_what(COUNTED_NOTES, k))
                                          : LITRYN_OK;
        }
        case LITRYN_SEMANTIC_CAPTION:
        case LITRYN_SEMANTIC_ENDNOTES:
            break;
    }
    return LITRYN_OK;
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
        litryn_deallocate(held->allocator, held, sizeof(*held), _Alignof(enclosure));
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
        litryn_semantic_facts_drop(p->list);
        enclosure_drop(p->round);
        litryn_deallocate(p->allocator, p, p->bytes, _Alignof(max_align_t));
    }
}

/* Whether `a` and `b` give what stands in them the same list. */
static bool enclosure_like(const enclosure *a, const enclosure *b)
{
    return !a->list == !b->list &&
           (a->list == b->list ||
            (a->list->of.inner.index == b->list->of.inner.index &&
             litryn_semantic_same_list(&a->list->of.list, &b->list->of.list)));
}

bool litryn_semantic_enclosure_same(const enclosure *a, const enclosure *b)
{
    for (; a != b && a && b && enclosure_like(a, b); a = a->outer, b = b->outer)
    {
    }
    return a == b;
}

/* What is round where the piece breaks off, held once: the last index's where the piece of this
 * name had one that says the same. */
static litryn_result enclosure_of(const work *w, const source *s, const enclosure **out)
{
    const litryn_semantic_stretch *of = &s->facts->of;
    /* The body it breaks off at stands in the text this piece is of: the item's, or a note's. */
    const bool listed = !s->collector && s->body == of->within.note && of->within.listed;
    const enclosure say = {.allocator = w->allocator,
                           .holders = 1,
                           .outer = w->list,
                           .list = listed ? s->facts : NULL};
    litryn_driver_reader reader = {0};
    const size_t at = w->last ? litryn_driver_sequence_named(w->last, s->identity) : SIZE_MAX;
    const enclosure *was = at == SIZE_MAX ? NULL : piece_at(w->last, &reader, at)->round;
    if (was && was->outer == say.outer && enclosure_like(was, &say))
    {
        ++((enclosure *)was)->holders;
        *out = was;
        return LITRYN_OK;
    }
    void *memory = NULL;
    TRY(litryn_allocate(w->allocator, sizeof(enclosure), _Alignof(enclosure), &memory));
    *(enclosure *)memory = say;
    if (say.outer)
    {
        ++((enclosure *)say.outer)->holders;
    }
    if (say.list)
    {
        litryn_semantic_facts_hold(say.list);
    }
    *out = memory;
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
    const size_t tallies = ROOM(w->tallies.length, tally);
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
                 .list = w->list ? w->list->list : NULL,
                 .round = round,
                 .entry_count = w->entries.length,
                 .issue_count = w->issues.length,
                 .reference_count = w->references.length,
                 .empty_count = w->empty_bodies.length,
                 .byline_count = w->bylines.length,
                 .tally_count = w->tallies.length};
    if (from->facts)
    {
        litryn_semantic_facts_hold(from->facts);
    }
    if (p->list)
    {
        litryn_semantic_facts_hold(p->list);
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
                 {&w->tallies, tallies, sizeof(tally)}};

    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); ++i)
    {
        if (parts[i].all->length)
        {
            memcpy(base + parts[i].at, parts[i].all->data, parts[i].all->length * parts[i].size);
        }
    }
    const litryn_semantic_entry *e = (const litryn_semantic_entry *)(const void *)(base + entries);
    size_t *order = (size_t *)(void *)(base + by_node);
    const bool first = part_begins(from);
    p->flags = (w->issues.length ? HAS_ISSUE : 0) | (w->references.length ? HAS_REFERENCE : 0) |
               (w->empty_bodies.length ? HAS_EMPTY : 0) | (w->bylines.length ? HAS_BYLINE : 0) |
               (w->open ? HAS_OPEN : 0) | (w->named ? HAS_NAME : 0) |
               (first && from->facts->drawn_count ? HAS_DRAWING : 0) |
               (first && from->facts->refers ? HAS_REFER : 0) |
               (first && from->facts->stopped_count ? HAS_STOPPED : 0);
    for (size_t i = 0; i < p->entry_count; ++i)
    {
        order[i] = i;
        p->flags |= HAS(e[i].kind) | (named(e[i].label) ? HAS_LABEL : 0) |
                    (e[i].pictureless ? HAS_PICTURELESS : 0) | (e[i].unmarked ? HAS_UNMARKED : 0) |
                    (litryn_semantic_reads_others(e + i) ? HAS_OTHERS : 0);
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
    p->tallies = (const tally *)(const void *)(base + tallies);
    *out = p;
    return LITRYN_OK;
}

/* The entries in the working storage counted and, with the rest of it, appended to `b` as the piece
 * `from`, handing on what is round the next. */
static litryn_result piece_place(work *w, const source *from, litryn_driver_build *b)
{
    const litryn_semantic_story *story = w->request->stories + from->story;
    litryn_semantic_entry *entries = w->entries.data;
    for (size_t i = 0; i < w->entries.length; ++i)
    {
        TRY(number_entry(w, entries + i, story->reading || story->repeated));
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
    w->now.round = round ? round : w->list;
    const size_t count[LITRYN_DRIVER_SPACES] = {[COUNT_ENTRIES] = p->entry_count,
                                                [COUNT_ITEMS] = part_begins(from),
                                                [COUNT_FEET] = from->feet,
                                                [COUNT_ENDS] = from->ends,
                                                [COUNT_COLLECTORS] = from->collector};
    w->made = litryn_stage_sum(w->made, p->entry_count);
    r = litryn_driver_build_chunk(b, from->identity, count, &w->now);
    r = r == LITRYN_OK ? litryn_driver_build_flags(b, p->flags) : r;
    r = r == LITRYN_OK ? litryn_driver_build_record(b, p) : r;
    litryn_semantic_piece_drop(NULL, p);
    return r;
}

litryn_result litryn_semantic_piece_make(work *w, const source *s, litryn_driver_build *b)
{
    piece_clear(w);
    TRY(s->resumes && !w->now.round ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK);
    w->list = s->resumes ? w->now.round->outer : w->now.round;
    TRY(s->facts ? piece_enter(w, s) : LITRYN_OK);
    return piece_place(w, s, b);
}
