/* The declarations of a graph as the chunks of a driver (PUBLISHING "The graph's declarations"):
 * every page, paginate, story, artwork and spread, with how many rows its reading added to each of
 * the graph's tables. The next graph takes them from there, without what later stages filled and
 * with their numbers and places moved, where its statement stands. What it read beside its own
 * statement it asked for by name. */
#include "publishing_rows.h"
#include "authored_reads.h"
#include "authored_value.h"
#include "litryn/vector.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* What a declaration asks for by name. A shared value is asked for by its id's hash, so that one
 * no value has is a name as well, and values whose ids hash alike are one name. */
#define ASKED_STYLES UINT64_C(1)
#define ASKED_SETTINGS UINT64_C(2)
/* How many rows of table t stand before the declarations'. */
#define ASKED_START UINT64_C(16)
#define ASKED_VALUE (UINT64_C(1) << 63)

/* What the unnamed are numbered by, handed from one declaration to the next. */
typedef struct running_numbers
{
    size_t frames, drawings, paginates, pages, spreads, hidden;
} running_numbers;

/* So many rows a declaration added to one table. */
typedef struct row_part
{
    size_t table, count;
} row_part;

/* What a declaration's reading added. */
typedef struct added_rows
{
    size_t holders, bytes;
    litryn_allocator allocator;
    size_t charged[2]; /* What it charged the budget: visits and records. */
    bool stands;       /* Whether all it added stands in rows that the next graph can take. */
    size_t part_count;
    row_part parts[];
} added_rows;

/* What a name gave when it was asked for last, and a number that no other answer to it has. A
 * shared number or colour, one with nothing behind it, is compared by what it is, and where a
 * table's rows begin by that; any other is another once its own statement is, or one it asks. */
typedef struct given_answer
{
    litryn_u64 name, version;
    litryn_publishing_value_kind kind;
    bool plain, contextual;
    litryn_quantity value;
    litryn_u32 rgb;
    size_t start;
} given_answer;

/* A statement that is no declaration. */
typedef struct beside
{
    litryn_u64 node;
    litryn_u64 kind;
} beside;

typedef enum statement_kind
{
    STATEMENT_OTHER,
    STATEMENT_DECLARATION,
    STATEMENT_STYLE,
    STATEMENT_VALUE,
    STATEMENT_SETTINGS,
    STATEMENT_KINDS
} statement_kind;

typedef struct statement
{
    litryn_authored_handle node;
    size_t start, end; /* In the edited file; both zero for one of another. */
    statement_kind kind;
    bool edited;
} statement;

typedef struct maker
{
    collector *c;
    litryn_publishing_rows *now;
    const litryn_publishing_rows *last; /* NULL: every declaration is read. */
    litryn_vector statements;           /* statement: the root's, as they are written. */
    litryn_vector order;                /* size_t: those of the edited file, as they stand. */
    litryn_vector units;                /* size_t: the statements that are declarations. */
    litryn_vector stands_for;      /* size_t: each unit's chunk in `last`, SIZE_MAX for none. */
    bool changed[STATEMENT_KINDS]; /* Whether a statement of it is edited, new or gone. */
    litryn_vector asked;           /* litryn_u64 */
    litryn_vector parts;           /* row_part */
    litryn_vector rows;            /* row_unit: rows on their way into the tables. */
    /* Where chunk `old` of the last graph's had its rows; and the same of the one that the oracle
     * asked for last. */
    row_count was, asked_was;
    size_t asked_chunk;
    /* Each row's number as it was read, for the tables in another order since: that of table t from
     * read_at[t] on, SIZE_MAX for one as it was read. */
    litryn_vector read_as;
    size_t read_at[LITRYN_PUBLISH_TABLES];
    /* The number of the table at each place (ROW_TABLE_COLLECTED). */
    unsigned short table_at[(sizeof(litryn_publishing) + sizeof(collector)) / sizeof(size_t)];
    size_t old, placed;   /* The last chunks and the units in the tables so far. */
    litryn_u64 version;   /* The answer `rows_read` gave last. */
    bool verifying, same; /* The declaration made last was taken, and is read for the oracle: what
                           * that says. */
} maker;

static void rows_drop(added_rows *h)
{
    if (h && !--h->holders)
    {
        const litryn_allocator a = h->allocator;
        litryn_deallocate(a, h, h->bytes, _Alignof(added_rows));
    }
}

static void record_hold(void *user, const void *record)
{
    (void)user;
    ++((added_rows *)(void *)(uintptr_t)record)->holders;
}

static void record_drop(void *user, const void *record)
{
    (void)user;
    rows_drop((added_rows *)(void *)(uintptr_t)record);
}

static size_t record_charge(void *user, const void *record)
{
    (void)user;
    return ((const added_rows *)record)->bytes;
}

static const litryn_driver_records row_records = {.hold = record_hold,
                                                  .drop = record_drop,
                                                  .charge = record_charge};

bool litryn_publish_rows_follow(const litryn_publishing *p)
{
    return p->rows && p->read && !p->has_lua && !p->left_out &&
           litryn_held_names_bytes(&p->names) / 2 <= p->rows->name_bytes;
}

void litryn_publish_rows_destroy(litryn_publishing_rows *r)
{
    if (!r)
    {
        return;
    }
    if (r->chunks)
    {
        litryn_driver_sequence_drop(r->chunks);
    }
    litryn_vector_destroy(&r->answers);
    litryn_vector_destroy(&r->beside);
    litryn_vector_destroy(&r->edited);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publishing_rows));
}

static litryn_result rows_init(litryn_allocator a, litryn_publishing_rows **out)
{
    litryn_publishing_rows *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_publishing_rows), (void **)&r));
    *r = (litryn_publishing_rows){.allocator = a};
    *out = r;
    TRY(litryn_vector_init(&r->answers, a, sizeof(given_answer), _Alignof(given_answer)));
    TRY(litryn_vector_init(&r->beside, a, sizeof(beside), _Alignof(beside)));
    return litryn_vector_init(&r->edited, a, sizeof(litryn_u64), _Alignof(litryn_u64));
}

static int by_number(const void *a, const void *b)
{
    const litryn_u64 x = *(const litryn_u64 *)a;
    const litryn_u64 y = *(const litryn_u64 *)b;
    return (x > y) - (x < y);
}

static bool numbered(const litryn_vector *numbers, litryn_u64 number)
{
    return numbers->length &&
           bsearch(&number, numbers->data, numbers->length, sizeof(number), by_number) != NULL;
}

/* Whether `range`, whose bytes begin at `at` now, changed what stands in [start, end) now, or an
 * end of it: what it took away there may have been its own, and an empty place there says nothing
 * of the side of the edit it is on. */
static bool range_meets(const litryn_edit_range *range, size_t at, size_t start, size_t end)
{
    return at <= end && at + range->length >= start;
}

/* The statements that `range` meets among the `edited`. */
static litryn_result range_edited(litryn_vector *edited, const litryn_authored_result *authored,
                                  litryn_authored_handle root,
                                  const litryn_authored_node_info *info,
                                  const litryn_edit_range *range, size_t at)
{
    litryn_authored_part part;
    size_t low = 0;
    size_t high = info->child_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (!litryn_authored_part_read(authored, root, info, middle, &part) || part.at.source_entry)
        {
            low = 0; /* Another file's among them, in no order with these. */
            break;
        }
        const bool before = part.at.start + part.at.length < at;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    for (size_t i = low; i < info->child_count; ++i)
    {
        if (!litryn_authored_part_read(authored, root, info, i, &part) || part.at.source_entry)
        {
            continue;
        }
        if (part.at.start > at + range->length)
        {
            break;
        }
        const litryn_u64 node = part.node.index;
        if (range_meets(range, at, part.at.start, part.at.start + part.at.length) &&
            !numbered(edited, node))
        {
            TRY(litryn_vector_append(edited, &node, 1));
            qsort(edited->data, edited->length, sizeof(node), by_number);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_rows_edited(litryn_publishing *p,
                                         const litryn_authored_followed *followed)
{
    if (!p->rows)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle root;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_root_content(followed->now, &root));
    TRY(litryn_authored_result_node(followed->now, root, &info));
    size_t count;
    const litryn_edit_range *range =
        litryn_edit_map_runs(&followed->changes, LITRYN_EDIT_SOURCE, &count);
    const litryn_edit_index index = litryn_edit_map_index(&followed->changes, LITRYN_EDIT_SOURCE);
    for (size_t i = 0; i < count; ++i)
    {
        TRY(range_edited(&p->rows->edited, followed->now, root, &info, range + i,
                         range[i].start + index.moved[i]));
    }
    return LITRYN_OK;
}

static litryn_u64 value_name(const char *id, size_t length)
{
    litryn_u64 h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ (unsigned char)id[i]) * UINT64_C(1099511628211);
    }
    return h | ASKED_VALUE;
}

static void ask(collector *c, litryn_u64 name)
{
    if (c->asked && c->asked_status == LITRYN_OK)
    {
        c->asked_status = litryn_vector_append(c->asked, &name, 1);
    }
}

void litryn_publish_asks_value(collector *c, const char *id, size_t length)
{
    if (c->asked)
    {
        ask(c, value_name(id, length));
    }
}

void litryn_publish_asks_styles(collector *c)
{
    ask(c, ASKED_STYLES);
}

/* The statements */

static const statement *statement_of(const maker *k, size_t i)
{
    return (const statement *)k->statements.data + i;
}

/* The statement of the edited file that holds `at`; SIZE_MAX for none. */
static size_t statement_holding(const maker *k, const litryn_authored_origin *at)
{
    const size_t *order = k->order.data;
    size_t lo = 0;
    size_t hi = k->order.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (statement_of(k, order[mid])->start <= at->start)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return SIZE_MAX;
    }
    const statement *s = statement_of(k, order[lo - 1]);
    return at->start + at->length <= s->end ? order[lo - 1] : SIZE_MAX;
}

/* Whether the edits since the last graph are in `s`, of the edited file. */
static bool statement_edited(const maker *k, const statement *s)
{
    if (!k->last)
    {
        return false;
    }
    if (numbered(&k->last->edited, s->node.index))
    {
        return true;
    }
    const graph_basis *basis = k->c->derive;
    if (basis->same || !s->end)
    {
        return false;
    }
    size_t count;
    const litryn_edit_range *range =
        litryn_edit_map_runs(&basis->reading.changes, LITRYN_EDIT_SOURCE, &count);
    const litryn_edit_index index =
        litryn_edit_map_index(&basis->reading.changes, LITRYN_EDIT_SOURCE);
    for (size_t i = 0; i < count; ++i)
    {
        if (range_meets(range + i, range[i].start + index.moved[i], s->start, s->end))
        {
            return true;
        }
    }
    return false;
}

/* Which kinds of statement are not the last graph's, in its order. */
static void kinds_compare(maker *k)
{
    const litryn_vector *now = &k->now->beside;
    const litryn_vector *last = k->last ? &k->last->beside : NULL;
    for (size_t kind = 0; kind < STATEMENT_KINDS; ++kind)
    {
        size_t i = 0;
        size_t j = 0;
        bool same = last != NULL;
        while (same)
        {
            const beside *x = now->data;
            const beside *y = last->data;
            while (i < now->length && x[i].kind != kind)
            {
                ++i;
            }
            while (j < last->length && y[j].kind != kind)
            {
                ++j;
            }
            if (i == now->length || j == last->length)
            {
                same = i == now->length && j == last->length;
                break;
            }
            same = x[i++].node == y[j++].node;
        }
        k->changed[kind] = k->changed[kind] || !same;
    }
}

static litryn_result statements_read(maker *k, litryn_authored_handle root, size_t count)
{
    collector *c = k->c;
    const size_t *declared = c->model->declarations.data;
    size_t d = 0;
    TRY(litryn_vector_reserve(&k->statements, count));
    for (size_t i = 0; i < count; ++i)
    {
        statement s = {.kind = STATEMENT_OTHER};
        TRY(litryn_authored_result_child(c->authored, root, i, &s.node));
        litryn_authored_origin at;
        if (litryn_authored_result_whole(c->authored, s.node, &at) == LITRYN_OK && !at.source_entry)
        {
            s.start = at.start;
            s.end = at.start + at.length;
        }
        const bool is_declared = d < c->model->declarations.length && declared[d] == i;
        d += is_declared;
        litryn_authored_node_info n;
        TRY(litryn_authored_result_itself(c->authored, s.node, &n));
        if (litryn_authored_handle_equal(s.node, c->model->configuration))
        {
            s.kind = STATEMENT_SETTINGS;
        }
        else if (is_declared && n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                 !omitted(c, s.node))
        {
            const char *command = "";
            TRY(litryn_publish_name(c, s.node, &command));
            s.kind = litryn_publish_declares(command) ? STATEMENT_DECLARATION
                     : !strcmp(command, "style")      ? STATEMENT_STYLE
                     : !strcmp(command, "let")        ? STATEMENT_VALUE
                                                      : STATEMENT_OTHER;
        }
        s.edited = statement_edited(k, &s);
        TRY(litryn_vector_append(&k->statements, &s, 1));
        if (s.end)
        {
            TRY(litryn_vector_append(&k->order, &i, 1));
        }
        if (s.kind == STATEMENT_DECLARATION)
        {
            TRY(litryn_vector_append(&k->units, &i, 1));
        }
        else
        {
            const beside b = {.node = s.node.index, .kind = (litryn_u64)s.kind};
            TRY(litryn_vector_append(&k->now->beside, &b, 1));
            k->changed[s.kind] = k->changed[s.kind] || s.edited;
        }
    }
    kinds_compare(k);
    /* They are written as they stand, but for files included among them. */
    const size_t *order = k->order.data;
    for (size_t i = 1; i < k->order.length; ++i)
    {
        if (statement_of(k, order[i])->start < statement_of(k, order[i - 1])->end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* What is asked for by name */

static given_answer *given(const litryn_publishing_rows *r, litryn_u64 name)
{
    return !r || !r->answers.length ? NULL
                                    : bsearch(&name, r->answers.data, r->answers.length,
                                              sizeof(given_answer), by_number);
}

static litryn_u64 given_version(const litryn_publishing_rows *r, litryn_u64 name)
{
    const given_answer *g = given(r, name);
    return g ? g->version : 0;
}

/* `g` with the last graph's number, where its answer is that one's. */
static litryn_result answer_number(maker *k, given_answer *g, bool changed)
{
    const given_answer *was = changed ? NULL : given(k->last, g->name);
    bool same = true;
    if (was && g->plain && g->kind == LITRYN_PUBLISHING_VALUE_QUANTITY && was->kind == g->kind)
    {
        TRY(litryn_quantity_equal(was->value, g->value, &same));
    }
    if (was && same && was->kind == g->kind && was->plain == g->plain && was->start == g->start &&
        was->contextual == g->contextual && was->rgb == g->rgb)
    {
        g->version = was->version;
        return LITRYN_OK;
    }
    return litryn_record_id_take(&k->now->versions, &g->version);
}

/* Whether any of these names gives something else than it gave the last graph. */
static bool any_changed(const maker *k, const litryn_vector *asked)
{
    const litryn_u64 *names = asked->data;
    for (size_t i = 0; i < asked->length; ++i)
    {
        if (!k->last || given_version(k->now, names[i]) != given_version(k->last, names[i]))
        {
            return true;
        }
    }
    return false;
}

/* Every name there is, in order, and what each shared value gives. */
static litryn_result values_answer(maker *k)
{
    const litryn_publishing *m = k->c->model;
    litryn_vector *answers = &k->now->answers;
    TRY(litryn_vector_reserve(answers, 2 + LITRYN_PUBLISH_TABLES + m->values.length));
    given_answer *all = answers->data;
    all[answers->length++] = (given_answer){.name = ASKED_STYLES};
    all[answers->length++] = (given_answer){.name = ASKED_SETTINGS};
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        all[answers->length++] = (given_answer){.name = ASKED_START + t};
    }
    given_answer *const named = all + answers->length;
    const litryn_publishing_value *values = m->values.data;
    for (size_t i = 0; i < m->values.length; ++i)
    {
        const litryn_publishing_value *v = values + i;
        const size_t holds = statement_holding(k, &v->whole);
        const bool number = v->kind == LITRYN_PUBLISHING_VALUE_QUANTITY;
        const bool color =
            v->kind == LITRYN_PUBLISHING_VALUE_COLOR && v->ink.space == LITRYN_INK_RGB;
        named[i] = (given_answer){.name = value_name(v->id, strlen(v->id)),
                                  /* One edited stands elsewhere in its statement, too. */
                                  .version = holds != SIZE_MAX && statement_of(k, holds)->edited,
                                  .kind = v->kind,
                                  .plain = number || color,
                                  .contextual = v->contextual,
                                  .value = v->value,
                                  .rgb = color ? v->rgb : 0};
    }
    if (m->values.length)
    {
        qsort(named, m->values.length, sizeof(*named), by_number);
    }
    for (size_t i = 0; i < m->values.length;)
    {
        given_answer g = named[i++];
        for (; i < m->values.length && named[i].name == g.name; ++i)
        {
            g.plain = false; /* Two ids of one name. */
            g.version |= named[i].version;
        }
        TRY(answer_number(k, &g, g.version || (!g.plain && k->changed[STATEMENT_VALUE])));
        all[answers->length++] = g;
    }
    return LITRYN_OK;
}

/* The settings a declaration starts from; then every style, read in the order written, and what
 * the declarations' rows come after. */
static litryn_result styles_read(maker *k)
{
    collector *c = k->c;
    TRY(answer_number(k, given(k->now, ASKED_SETTINGS),
                      k->changed[STATEMENT_SETTINGS] || any_changed(k, &c->settings_asked)));
    k->asked.length = 0;
    c->asked = &k->asked;
    litryn_result r = litryn_vector_append(&k->asked, &(litryn_u64){ASKED_SETTINGS}, 1);
    for (size_t i = 0; r == LITRYN_OK && i < k->statements.length; ++i)
    {
        if (statement_of(k, i)->kind == STATEMENT_STYLE)
        {
            r = litryn_publish_style_statement(c, statement_of(k, i)->node);
        }
    }
    c->asked = NULL;
    r = r == LITRYN_OK ? c->asked_status : r;
    TRY(litryn_publish_stage(c, r));
    TRY(litryn_publish_style_mark_room(c)); /* Which is no declaration's. */
    TRY(answer_number(k, given(k->now, ASKED_STYLES),
                      k->changed[STATEMENT_STYLE] || any_changed(k, &k->asked)));
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        given_answer *g = given(k->now, ASKED_START + t);
        g->start = litryn_publish_table_rows(c, t)->length;
        TRY(answer_number(k, g, false));
    }
    return LITRYN_OK;
}

/* A declaration's rows, taken from the tables they stand in */

static size_t units_of(size_t bytes)
{
    return (bytes + sizeof(row_unit) - 1) / sizeof(row_unit);
}

/* Room for `bytes` more at the end of `units` (row_unit): *out it. */
static litryn_result units_more(litryn_vector *units, size_t bytes, void **out)
{
    const size_t more = units_of(bytes);
    TRY(litryn_vector_reserve(units, units->length + more));
    *out = (row_unit *)units->data + units->length;
    units->length += more;
    return LITRYN_OK;
}

static size_t table_number(const maker *k, size_t at)
{
    return k->table_at[at / sizeof(size_t)];
}

/* The table a row's link names. */
static bool link_table(const maker *k, const row_link *link, const void *row, size_t *t)
{
    size_t in = link->in;
    if (link->form == ROW_LINK_OBJECT)
    {
        static const size_t objects[] = {
            [LITRYN_PUBLISHING_NODE_FRAME] = offsetof(litryn_publishing, frames),
            [LITRYN_PUBLISHING_NODE_GRAPHIC] = offsetof(litryn_publishing, graphics),
            [LITRYN_PUBLISHING_NODE_IMAGE] = offsetof(litryn_publishing, images),
            [LITRYN_PUBLISHING_NODE_INSTANCE] = offsetof(litryn_publishing, placements),
            [LITRYN_PUBLISHING_NODE_TEXT] = offsetof(litryn_publishing, furniture)};
        const unsigned kind = (unsigned)((const litryn_publishing_node *)row)->kind;
        if (kind >= sizeof(objects) / sizeof(*objects) || !objects[kind])
        {
            return false;
        }
        in = objects[kind];
    }
    *t = table_number(k, in);
    return true;
}

/* `each` at every number by which `row` names others, with its link, until one is refused. */
typedef bool row_link_visit(void *user, const row_link *link, void *at);

static bool row_links(const row_link *links, void *record, row_link_visit *each, void *user)
{
    for (const row_link *link = links; link->count; ++link)
    {
        for (size_t i = 0; i < link->count; ++i)
        {
            void *at = (unsigned char *)record + link->at + i * link->stride;
            if (!(link->inside ? row_links(link->inside, at, each, user) : each(user, link, at)))
            {
                return false;
            }
        }
    }
    return true;
}

/* Whether `row` names a range of no rows by it. */
static bool names_no_rows(const row_link *link, const void *row)
{
    return link->some && !*(const size_t *)(const void *)((const unsigned char *)row + link->some);
}

/* A row being read over once it is in its table: what it names before its declaration's own. */
typedef struct reading_row
{
    maker *k;
    const graph_mark *first;
    const void *row;
    litryn_result status;
} reading_row;

static bool link_read(void *user, const row_link *link, void *at)
{
    reading_row *r = user;
    size_t t;
    switch (link->form)
    {
        case ROW_LINK_APART:
            return !*(const size_t *)at;
        case ROW_LINK_APART_64:
            return !*(const litryn_u64 *)at;
        case ROW_LINK_APART_FLAG:
            return !*(const bool *)at;
        case ROW_LINK_PAGES:
        case ROW_LINK_SET_IN:
            return true;
        default:
            break;
    }
    const size_t number = *(const size_t *)at;
    if (number != SIZE_MAX && number >= link->plus && !names_no_rows(link, r->row) &&
        link_table(r->k, link, r->row, &t) && number - link->plus < r->first->rows[t])
    {
        r->status = litryn_vector_append(&r->k->asked, &(litryn_u64){ASKED_START + t}, 1);
    }
    return r->status == LITRYN_OK;
}

/* A row being taken into the tables where a declaration begins at `to`, from those where it began
 * at `from`, its places moved with the edits since where there are any. */
typedef struct taking
{
    const maker *k;
    const row_count *from, *to, *end; /* And where the last one's ended. */
    litryn_edit_index edits;
    const void *row;
} taking;

static bool link_moved(void *user, const row_link *link, void *at)
{
    const taking *m = user;
    const maker *k = m->k;
    if (link->form == ROW_LINK_APART || link->form == ROW_LINK_APART_64 ||
        link->form == ROW_LINK_APART_FLAG)
    {
        return true;
    }
    size_t *number = at;
    if (link->form == ROW_LINK_PAGES)
    {
        *number += m->to->pages - m->from->pages;
        return true;
    }
    const size_t pages = table_number(k, offsetof(litryn_publishing, pages));
    if (link->form == ROW_LINK_SET_IN)
    {
        *number += (m->to->rows[pages] - m->to->pages) - (m->from->rows[pages] - m->from->pages);
        return true;
    }
    size_t t;
    if (*number == SIZE_MAX || *number < link->plus || names_no_rows(link, m->row) ||
        !link_table(k, link, m->row, &t))
    {
        return true;
    }
    size_t row = *number - link->plus;
    row = k->read_at[t] == SIZE_MAX ? row : ((const size_t *)k->read_as.data)[k->read_at[t] + row];
    if (link->plus && row >= m->end->rows[t])
    {
        *number = 0; /* A row that a later stage made, and named here where there was none. */
        return true;
    }
    row += row >= m->from->rows[t] ? m->to->rows[t] - m->from->rows[t] : 0;
    *number = row + link->plus;
    return true;
}

static bool origin_moved(void *user, litryn_authored_origin *at, const litryn_authored_origin *o)
{
    (void)o;
    return !litryn_authored_origin_local(*at) ||
           litryn_edit_index_interval(&((const taking *)user)->edits, at->start, at->length,
                                      &at->start) != LITRYN_EDIT_INSIDE;
}

static bool has_name(const void *at)
{
    return **(const char *const *)at != 0;
}

/* `row` of table t with nothing in it that a later stage fills. */
static void row_unfilled(const graph_table *table, void *row)
{
    for (const row_late *late = table->later; late->size; ++late)
    {
        const void *where = (const unsigned char *)row + late->where;
        void *at = (unsigned char *)row + late->at;
        if (late->when == ROW_NAMED ? !has_name(where)
                                    : late->when == ROW_FLAGGED && !*(const bool *)where)
        {
            continue;
        }
        switch (late->as)
        {
            case ROW_READ_ZERO:
            case ROW_READ_GIVEN:
            case ROW_READ_NONE:
                memset(at, late->as == ROW_READ_NONE ? 0xff : 0, late->size);
                break;
            case ROW_READ_NO_NAME:
                *(const char **)at = "";
                break;
            case ROW_READ_NO_LENGTH:
                for (size_t i = 0; i < late->size / sizeof(litryn_quantity_length); ++i)
                {
                    ((litryn_quantity_length *)at)[i] =
                        (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
                }
                break;
            case ROW_READ_PLACE:
                *(litryn_affine *)at = litryn_affine_identity();
                break;
        }
    }
}

static const litryn_vector *row_places(const litryn_publishing *p, const graph_table *table)
{
    return (const litryn_vector *)(const void *)((const unsigned char *)p + table->places);
}

/* Row `number` of table t as it was read, in `row`, from the table `rows` it is in now. */
static litryn_result row_taken(taking *m, const litryn_publishing *p, size_t t, size_t number,
                               void *row)
{
    const graph_table *table = litryn_publish_table(t);
    const litryn_vector *rows = litryn_publish_graph_rows(p, t);
    const litryn_vector *places = table->places ? row_places(p, table) : NULL;
    if (places && number < places->length)
    {
        number = ((const size_t *)places->data)[number];
    }
    if (number >= rows->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(row, (const unsigned char *)rows->data + number * table->size, table->size);
    row_unfilled(table, row);
    m->row = row;
    (void)row_links(table->links, row, link_moved, m);
    return !m->edits.count || !table->fields ||
                   litryn_publish_row_origins(table->fields, row, NULL, origin_moved, m)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The rows added since `first`, all of a declaration's reading: how many, what they ask for, and
 * whether they can be taken. */
static litryn_result rows_added(maker *k, const graph_mark *first, bool stands,
                                const size_t charged[2], added_rows **out)
{
    collector *c = k->c;
    const litryn_publishing *m = c->model;
    k->parts.length = 0;
    reading_row r = {.k = k, .first = first};
    stands = stands && m->field_count == first->field_count &&
             m->grown_count == first->grown_count && m->copy_count == first->copy_count &&
             m->text_uses == first->text_uses && m->spots_disputed == first->spots_disputed;
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const litryn_vector *rows = litryn_publish_table_rows(c, t);
        const graph_table *table = litryn_publish_table(t);
        const row_part part = {.table = t, .count = rows->length - first->rows[t]};
        if (!part.count)
        {
            continue;
        }
        TRY(litryn_vector_append(&k->parts, &part, 1));
        stands = stands && table->links;
        for (size_t i = first->rows[t]; stands && i < rows->length; ++i)
        {
            r.row = (const unsigned char *)rows->data + i * table->size;
            stands = row_links(table->links, (unsigned char *)rows->data + i * table->size,
                               link_read, &r);
            TRY(r.status);
        }
    }
    const size_t bytes = sizeof(added_rows) + k->parts.length * sizeof(row_part);
    added_rows *h = NULL;
    TRY(litryn_allocate(m->allocator, bytes, _Alignof(added_rows), (void **)&h));
    *h = (added_rows){.holders = 1,
                      .bytes = bytes,
                      .allocator = m->allocator,
                      .charged = {charged[0], charged[1]},
                      .stands = stands,
                      .part_count = k->parts.length};
    if (k->parts.length)
    {
        memcpy(h->parts, k->parts.data, k->parts.length * sizeof(row_part));
    }
    *out = h;
    return LITRYN_OK;
}

/* `at` behind what a declaration added. */
static void count_past(row_count *at, const litryn_driver_chunk *chunk)
{
    const added_rows *h = chunk->record;
    for (size_t i = 0; i < h->part_count; ++i)
    {
        at->rows[h->parts[i].table] += h->parts[i].count;
    }
    at->pages += chunk->count[0];
}

/* The rows of a last graph's declaration, which begin there at `from`, after those the tables
 * have. */
static litryn_result rows_take(maker *k, const added_rows *h, const row_count *from)
{
    collector *c = k->c;
    const graph_basis *basis = c->derive;
    graph_mark first;
    litryn_publish_mark(c, &first);
    row_count to = {.pages = c->declared_pages};
    memcpy(to.rows, first.rows, sizeof(to.rows));
    taking m = {.k = k, .from = from, .to = &to, .end = &k->last->end};
    if (!basis->same)
    {
        m.edits = litryn_edit_map_index(&basis->reading.changes, LITRYN_EDIT_SOURCE);
    }
    for (size_t i = 0; i < h->part_count; ++i)
    {
        const row_part *part = h->parts + i;
        litryn_vector *rows = litryn_publish_table_rows(c, part->table);
        TRY(litryn_vector_reserve(rows, rows->length + part->count));
        for (size_t n = 0; n < part->count; ++n)
        {
            TRY(row_taken(&m, basis->last, part->table, from->rows[part->table] + n,
                          (unsigned char *)rows->data + rows->length * rows->element_size));
            ++rows->length;
        }
    }
    litryn_publish_style_facts(
        c, first.rows[table_number(k, offsetof(litryn_publishing, style_facts))]);
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, h->charged[0]));
    return litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, h->charged[1]);
}

/* The oracle */

/* A copy of each row from `from` on of every table that rows are taken from, behind `out`'s. */
static litryn_result rows_copied(maker *k, const size_t *from, litryn_vector *out)
{
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const litryn_vector *rows = litryn_publish_table_rows(k->c, t);
        const size_t bytes = (rows->length - from[t]) * rows->element_size;
        void *to = NULL;
        if (litryn_publish_table(t)->links && bytes)
        {
            TRY(units_more(out, bytes, &to));
            memcpy(to, (const unsigned char *)rows->data + from[t] * rows->element_size, bytes);
        }
    }
    return LITRYN_OK;
}

/* Whether a row that was read and one that was taken say the same, as far as the compiler tells
 * what lies between their members: a stage that fills one of them may write that too. Both are the
 * oracle's own. */
static bool row_same(const graph_table *table, void *read, void *taken)
{
    for (const row_late *late = table->later; late->size; ++late)
    {
        void *at = (unsigned char *)read + late->at;
        if (late->as == ROW_READ_GIVEN || (late->as == ROW_READ_NO_NAME && !has_name(at)))
        {
            memcpy(at, (unsigned char *)taken + late->at, late->size); /* Whichever "" it is. */
        }
    }
    if (ROWS_SETTLE)
    {
        table->settle(read);
        table->settle(taken);
    }
    return !ROWS_SETTLE || !memcmp(read, taken, table->size);
}

/* Whether rows_copied's `taken` units at `units` say what the as many behind them do, which were
 * read: both of every row the tables have from `from` on. */
static bool rows_same(collector *c, const size_t *from, row_unit *units, size_t taken)
{
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const graph_table *table = litryn_publish_table(t);
        const size_t count = table->links ? litryn_publish_table_rows(c, t)->length - from[t] : 0;
        for (size_t i = 0; i < count; ++i)
        {
            unsigned char *row = (unsigned char *)units + i * table->size;
            if (!row_same(table, row + taken * sizeof(row_unit), row))
            {
                return false;
            }
        }
        units += units_of(count * table->size);
    }
    return true;
}

/* The walk */

/* Where the last graph's first declaration had its rows. */
static void rows_start(const litryn_publishing_rows *r, row_count *out)
{
    *out = (row_count){0};
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const given_answer *at = given(r, ASKED_START + t);
        out->rows[t] = at ? at->start : 0;
    }
}

static running_numbers numbers_of(const collector *c)
{
    return (running_numbers){.frames = c->unnamed_frames,
                             .drawings = c->drawings,
                             .paginates = c->unnamed_paginates,
                             .pages = c->unnamed_pages,
                             .spreads = c->spreads,
                             .hidden = c->hidden};
}

static void numbers_set(collector *c, const running_numbers *n)
{
    c->unnamed_frames = n->frames;
    c->drawings = n->drawings;
    c->unnamed_paginates = n->paginates;
    c->unnamed_pages = n->pages;
    c->spreads = n->spreads;
    c->hidden = n->hidden;
}

static int by_fact(const void *a, const void *b)
{
    const style_fact *x = a;
    const style_fact *y = b;
    return x->style != y->style ? (x->style > y->style) - (x->style < y->style)
                                : (x->entry > y->entry) - (x->entry < y->entry);
}

/* The facts from `from` on, each once and in one order. */
static void facts_settle(litryn_vector *facts, size_t from)
{
    style_fact *f = facts->data;
    size_t n = from;
    if (facts->length > from + 1)
    {
        qsort(f + from, facts->length - from, sizeof(*f), by_fact);
    }
    for (size_t i = from; i < facts->length; ++i)
    {
        if (n == from || by_fact(f + n - 1, f + i))
        {
            f[n++] = f[i];
        }
    }
    facts->length = n;
}

/* Declaration `i` read into the tables, and its chunk. */
static litryn_result unit_read(maker *k, size_t i, litryn_driver_build *b)
{
    collector *c = k->c;
    const statement *s = statement_of(k, ((const size_t *)k->units.data)[i]);
    graph_mark first;
    litryn_publish_mark(c, &first);
    const size_t pages = c->declared_pages;
    const size_t lua = c->lua_reads;
    const size_t noted = c->builds->noted;
    const size_t charged[2] = {c->budget.visits, c->budget.records};
    k->asked.length = 0;
    const litryn_u64 settings = ASKED_SETTINGS;
    TRY(litryn_vector_append(&k->asked, &settings, 1));
    c->asked = &k->asked;
    const litryn_result r = litryn_publish_declaration(c, s->node);
    c->asked = NULL;
    TRY(r);
    TRY(c->asked_status);
    facts_settle(&c->model->style_facts,
                 first.rows[table_number(k, offsetof(litryn_publishing, style_facts))]);
    const size_t spent[2] = {c->budget.visits - charged[0], c->budget.records - charged[1]};
    added_rows *added = NULL;
    TRY(rows_added(k, &first,
                   !c->module && c->lua_reads == lua && c->builds->noted == noted &&
                       !c->builds->nodes.length,
                   spent, &added));
    if (!added)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A declaration read has its rows, none or some. */
    }
    const running_numbers numbers = numbers_of(c);
    const size_t count[LITRYN_DRIVER_SPACES] = {c->declared_pages - pages};
    litryn_result made = litryn_driver_build_chunk(b, s->node.index, count, &numbers);
    if (added->stands && k->asked.length)
    {
        qsort(k->asked.data, k->asked.length, sizeof(litryn_u64), by_number);
    }
    const litryn_u64 *asked = k->asked.data;
    for (size_t a = 0; added->stands && made == LITRYN_OK && a < k->asked.length; ++a)
    {
        if (!a || asked[a] != asked[a - 1])
        {
            const litryn_u64 version = given_version(k->now, asked[a]);
            made = litryn_driver_build_read(b, asked[a], 0, &version, sizeof(version));
        }
    }
    made = made == LITRYN_OK ? litryn_driver_build_record(b, added) : made;
    rows_drop(added);
    return made;
}

/* The last graph's chunks before `end` not in the tables yet: taken, each has its rows. */
static litryn_result taken_put(maker *k, size_t end)
{
    const size_t pages = k->c->model->pages.length;
    for (; k->old < end; ++k->old)
    {
        litryn_driver_chunk chunk;
        TRY(litryn_driver_sequence_chunk(k->last->chunks, k->old, &chunk));
        if (!((const added_rows *)chunk.record)->stands)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(rows_take(k, chunk.record, &k->was));
        count_past(&k->was, &chunk);
        k->c->declared_pages += chunk.count[0];
        numbers_set(k->c, chunk.prefix);
        ++k->placed;
    }
    if (k->c->model->pages.length != pages)
    {
        litryn_publish_bind_papers(k->c->model);
    }
    return LITRYN_OK;
}

static litryn_result rows_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    maker *k = user;
    k->version = given_version(k->now, name);
    *value = (const unsigned char *)&k->version;
    *length = sizeof(k->version);
    *known = true;
    return LITRYN_OK;
}

/* The unit that the last graph's chunk `old` is now, the next one of those that stand where it
 * is none any more. */
static size_t unit_at(const maker *k, size_t old)
{
    const size_t *of = k->stands_for.data;
    size_t i = k->placed;
    while (i < k->units.length && (of[i] == SIZE_MAX || of[i] < old))
    {
        ++i;
    }
    return i;
}

/* The oracle's: the last graph's chunk `at` taken, and read again in its place. */
static litryn_result taken_read(maker *k, litryn_driver_build *build, size_t at, const void *prefix)
{
    collector *c = k->c;
    litryn_driver_chunk chunk;
    if (at < k->asked_chunk)
    {
        rows_start(k->last, &k->asked_was);
        k->asked_chunk = 0;
    }
    for (; k->asked_chunk < at; ++k->asked_chunk)
    {
        TRY(litryn_driver_sequence_chunk(k->last->chunks, k->asked_chunk, &chunk));
        count_past(&k->asked_was, &chunk);
    }
    TRY(litryn_driver_sequence_chunk(k->last->chunks, at, &chunk));
    const size_t placed = k->placed;
    k->placed = 0;
    const size_t unit = unit_at(k, at);
    k->placed = placed;
    graph_mark first;
    litryn_publish_mark(c, &first);
    TRY(rows_take(k, chunk.record, &k->asked_was));
    k->rows.length = 0;
    TRY(rows_copied(k, first.rows, &k->rows));
    const size_t taken = k->rows.length;
    litryn_publish_go_back(c, &first);
    numbers_set(c, prefix);
    TRY(unit_read(k, unit, build));
    TRY(rows_copied(k, first.rows, &k->rows));
    k->same = k->rows.length == 2 * taken && rows_same(c, first.rows, k->rows.data, taken);
    litryn_publish_go_back(c, &first);
    return LITRYN_OK;
}

static litryn_result rows_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    (void)bases;
    maker *k = user;
    *made = true;
    k->verifying = why == LITRYN_DRIVER_VERIFY;
    if (k->verifying)
    {
        return taken_read(k, build, at, prefix);
    }
    TRY(taken_put(k, at));
    const size_t until = unit_at(k, *end);
    for (; k->placed < until; ++k->placed)
    {
        TRY(unit_read(k, k->placed, build));
    }
    for (; k->old < *end; ++k->old)
    {
        litryn_driver_chunk chunk;
        TRY(litryn_driver_sequence_chunk(k->last->chunks, k->old, &chunk));
        count_past(&k->was, &chunk);
    }
    return LITRYN_OK;
}

static void rows_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const added_rows *h = chunk->record;
    *shape = h ? h->bytes : 0;
}

/* The oracle's: a taken declaration's rows, and those it reads as now. One made anew is never said
 * to be the one it replaces, as not every compiler tells. */
static litryn_result rows_equal(void *user, const litryn_driver_chunk *made,
                                const litryn_driver_chunk *candidate, bool *equal)
{
    const maker *k = user;
    const added_rows *a = made->record;
    const added_rows *b = candidate->record;
    *equal = k->verifying && k->same && a->stands && b->stands && a->part_count == b->part_count &&
             a->charged[0] == b->charged[0] && a->charged[1] == b->charged[1] &&
             !memcmp(a->parts, b->parts, a->part_count * sizeof(*a->parts));
    return LITRYN_OK;
}

/* Which of the last graph's chunks are these declarations, and which of them are read again:
 * *positions, those edited, gone, whose rows can't be taken, or beside one that is new. */
static litryn_result chunks_named(maker *k, litryn_vector *positions)
{
    const litryn_driver_sequence *last = k->last->chunks;
    const size_t count = litryn_driver_sequence_count(last);
    const size_t *units = k->units.data;
    litryn_driver_reader reader = {0};
    size_t next = 0; /* The last chunks before it are accounted for. */
    size_t named = 0;
    for (size_t i = 0; i <= k->units.length; ++i)
    {
        size_t old = count;
        if (i < k->units.length)
        {
            old = litryn_driver_sequence_named(last, statement_of(k, units[i])->node.index);
            old = old == SIZE_MAX || old < next ? SIZE_MAX : old;
            TRY(litryn_vector_append(&k->stands_for, &old, 1));
        }
        size_t from = next;
        size_t to;
        if (old == SIZE_MAX)
        {
            /* A new one is made with the chunk before it, or the first. */
            from = next ? next - 1 : 0;
            to = from + 1;
        }
        else
        {
            const bool again =
                i < k->units.length &&
                (statement_of(k, units[i])->edited ||
                 !((const added_rows *)litryn_driver_record_at(last, &reader, old))->stands);
            to = again ? old + 1 : old;
            next = i < k->units.length ? old + 1 : next;
        }
        for (size_t at = from > named ? from : named; at < to; ++at)
        {
            TRY(litryn_vector_append(positions, &at, 1));
        }
        named = to > named ? to : named;
    }
    return LITRYN_OK;
}

/* The numbers by which the last graph's tables in another order since have their rows, as the rows
 * were read. */
static litryn_result numbers_read(maker *k, const litryn_publishing *p)
{
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const graph_table *table = litryn_publish_table(t);
        k->read_at[t] = SIZE_MAX;
        const litryn_vector *places = table->places ? row_places(p, table) : NULL;
        if (!places || !places->length)
        {
            continue;
        }
        const size_t count = litryn_publish_graph_rows(p, t)->length;
        const size_t at = k->read_as.length;
        TRY(litryn_vector_reserve(&k->read_as, at + count));
        size_t *number = (size_t *)k->read_as.data + at;
        memset(number, 0xff, count * sizeof(*number));
        const size_t *place = places->data;
        for (size_t i = 0; i < places->length; ++i)
        {
            number[place[i]] = i;
        }
        k->read_as.length = at + count;
        k->read_at[t] = at;
    }
    return LITRYN_OK;
}

/* Whether the last graph's declarations can be taken where what they asked for stands: all else
 * that was declared is as it was. */
static bool can_follow(const maker *k)
{
    const collector *c = k->c;
    const litryn_publishing_rows *last = k->last;
    litryn_driver_reader reader = {0};
    const running_numbers numbers = numbers_of(c);
    return !c->builds->nodes.length && !c->model->has_lua &&
           litryn_driver_sequence_count(last->chunks) && k->units.length &&
           !memcmp(litryn_driver_handed_at(last->chunks, &reader, 0), &numbers, sizeof(numbers)) &&
           !k->changed[STATEMENT_OTHER];
}

static litryn_result chunks_make(maker *k, litryn_stage_count *work)
{
    collector *c = k->c;
    litryn_driver_sequence *out = NULL;
    if (k->last && can_follow(k))
    {
        TRY(numbers_read(k, c->derive->last));
        rows_start(k->last, &k->was);
        k->asked_was = k->was;
        litryn_vector positions;
        litryn_result r =
            litryn_vector_init(&positions, c->model->allocator, sizeof(size_t), _Alignof(size_t));
        r = r == LITRYN_OK ? chunks_named(k, &positions) : r;
        const litryn_driver_change change = {.positions = positions.data,
                                             .position_count = positions.length};
        const litryn_driver_stage stage = {.user = k,
                                           .read = rows_read,
                                           .make = rows_make,
                                           .shape = rows_shape,
                                           .equal = rows_equal,
                                           .verify = c->derive->verify};
        litryn_driver_report report = {0};
        r = r == LITRYN_OK ? litryn_driver_walk(c->model->allocator, k->last->chunks, &change,
                                                &stage, &report, &out)
                           : r;
        litryn_vector_destroy(&positions);
        r = r == LITRYN_OK ? taken_put(k, litryn_driver_sequence_count(k->last->chunks)) : r;
        r = r == LITRYN_OK && k->placed != k->units.length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        litryn_driver_report_count(&report, work);
        k->now->chunks = out;
        k->now->name_bytes = k->last->name_bytes;
        return r;
    }
    litryn_driver_build build;
    const running_numbers numbers = numbers_of(c);
    litryn_result r = litryn_driver_build_init_records(&build, c->model->allocator, sizeof(numbers),
                                                       &numbers, &row_records, NULL);
    for (size_t i = 0; r == LITRYN_OK && i < k->units.length; ++i)
    {
        r = unit_read(k, i, &build);
    }
    r = r == LITRYN_OK ? litryn_driver_build_commit(&build, &out) : r;
    litryn_driver_build_destroy(&build);
    k->now->chunks = out;
    k->now->name_bytes = litryn_held_names_bytes(&c->model->names) + 4096;
    return r;
}

static litryn_result maker_init(maker *k, collector *c)
{
    const litryn_allocator a = c->model->allocator;
    *k = (maker){.c = c};
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const size_t at = litryn_publish_table(t)->at;
        const bool graph = (const void *)litryn_publish_table_rows(c, t) ==
                           (const void *)((const unsigned char *)c->model + at);
        k->table_at[(graph ? at : ROW_TABLE_COLLECTED + at) / sizeof(size_t)] = (unsigned short)t;
    }
    TRY(litryn_vector_init(&k->statements, a, sizeof(statement), _Alignof(statement)));
    TRY(litryn_vector_init(&k->order, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&k->units, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&k->stands_for, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&k->asked, a, sizeof(litryn_u64), _Alignof(litryn_u64)));
    TRY(litryn_vector_init(&k->parts, a, sizeof(row_part), _Alignof(row_part)));
    TRY(litryn_vector_init(&k->read_as, a, sizeof(size_t), _Alignof(size_t)));
    return litryn_vector_init(&k->rows, a, sizeof(row_unit), _Alignof(row_unit));
}

static void maker_destroy(maker *k)
{
    litryn_vector *const all[] = {&k->statements, &k->order, &k->units, &k->stands_for,
                                  &k->asked,      &k->parts, &k->rows,  &k->read_as};
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); ++i)
    {
        litryn_vector_destroy(all[i]);
    }
}

litryn_result litryn_publish_declaration_rows(collector *c, litryn_authored_handle root,
                                              size_t count)
{
    litryn_publishing_rows *now = NULL;
    litryn_result r = rows_init(c->model->allocator, &now);
    maker k = {0};
    r = r == LITRYN_OK ? maker_init(&k, c) : r;
    k.now = now;
    k.last = c->derive ? c->derive->rows : NULL;
    if (r == LITRYN_OK)
    {
        now->versions = k.last ? k.last->versions : (litryn_record_ids){0};
        r = statements_read(&k, root, count);
    }
    r = r == LITRYN_OK ? values_answer(&k) : r;
    r = r == LITRYN_OK ? styles_read(&k) : r;
    r = r == LITRYN_OK ? chunks_make(&k, &c->report.work) : r;
    for (size_t t = 0; r == LITRYN_OK && t < LITRYN_PUBLISH_TABLES; ++t)
    {
        now->end.rows[t] = litryn_publish_table_rows(c, t)->length;
    }
    if (r == LITRYN_OK && c->derive && c->derive->verify)
    {
        row_count first;
        rows_start(now, &first);
        r = rows_copied(&k, first.rows, &c->rows_read);
    }
    r = litryn_publish_stage(c, r);
    maker_destroy(&k);
    if (r != LITRYN_OK || c->module)
    {
        litryn_publish_rows_destroy(now);
        return r;
    }
    c->model->rows = now;
    return LITRYN_OK;
}

/* Whether each row of one declaration, its rows from `at` on, is the one at `read` once taken from
 * its table. */
static litryn_result rows_stood(taking *take, const litryn_publishing *m, const added_rows *h,
                                const row_count *at, row_unit *const *read, litryn_vector *room)
{
    for (size_t i = 0; i < h->part_count; ++i)
    {
        const row_part *part = h->parts + i;
        const graph_table *table = litryn_publish_table(part->table);
        unsigned char *rows = (unsigned char *)read[part->table];
        void *row = NULL;
        room->length = 0;
        TRY(units_more(room, table->size, &row));
        for (size_t n = 0; n < part->count; ++n)
        {
            const size_t number = at->rows[part->table] + n;
            TRY(row_taken(take, m, part->table, number, row));
            const size_t from = number - take->from->rows[part->table];
            if (!row_same(table, rows + from * table->size, row))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_rows_stand(collector *c)
{
    litryn_publishing *m = c->model;
    if (!m->rows || !c->derive || !c->derive->verify || m->has_lua || m->left_out)
    {
        return LITRYN_OK;
    }
    maker k;
    row_count first;
    rows_start(m->rows, &first);
    row_count at = first;
    row_unit *read[LITRYN_PUBLISH_TABLES];
    row_unit *next = c->rows_read.data;
    for (size_t t = 0; t < LITRYN_PUBLISH_TABLES; ++t)
    {
        const graph_table *table = litryn_publish_table(t);
        read[t] = next;
        next += table->links ? units_of((m->rows->end.rows[t] - first.rows[t]) * table->size) : 0;
    }
    litryn_result r = maker_init(&k, c);
    r = r == LITRYN_OK ? numbers_read(&k, m) : r;
    taking take = {.k = &k, .from = &first, .to = &first, .end = &m->rows->end};
    for (size_t i = 0; r == LITRYN_OK && i < litryn_driver_sequence_count(m->rows->chunks); ++i)
    {
        litryn_driver_chunk chunk;
        r = litryn_driver_sequence_chunk(m->rows->chunks, i, &chunk);
        if (r == LITRYN_OK && ((const added_rows *)chunk.record)->stands)
        {
            r = rows_stood(&take, m, chunk.record, &at, read, &k.rows);
        }
        if (r == LITRYN_OK)
        {
            count_past(&at, &chunk);
        }
    }
    maker_destroy(&k);
    return r;
}
