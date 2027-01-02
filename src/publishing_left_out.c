/* What a document's graph is built without (LANGUAGE "Problems and their stand-ins"): the part of
 * the document each problem leaves out, the parts a build reads each on its own so that one build
 * finds every problem a reading of the rest meets, and what a graph tells of what it left out. */
#include "affine.h"
#include "authored_value.h"
#include "litryn/vector.h"
#include "problem_text.h"
#include "publishing_internal.h"
#include "quantity.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A picture in text a build drew: its spelling's key (litryn_publishing_drawn_key), where it is
 * written, its call (null for one Lua made), whether that is a use, and the order they were drawn
 * in. */
typedef struct drawn_picture
{
    char key[64];
    litryn_authored_origin at;
    litryn_authored_handle call;
    bool used;
    size_t order;
} drawn_picture;

/* A node left out with its problem, the row of the same number, and graph_builds.noted once it was.
 */
typedef struct left_out_node
{
    litryn_authored_handle node;
    size_t noted;
} left_out_node;

litryn_result litryn_publish_builds_init(graph_builds *b, litryn_allocator allocator,
                                         const litryn_authored_result *authored,
                                         const litryn_publishing_pictures *pictures,
                                         litryn_publishing_lua_values *lua)
{
    *b = (graph_builds){.allocator = allocator,
                        .of = authored,
                        .pictures = pictures,
                        .lua = lua,
                        .count = litryn_authored_result_node_count(authored)};
    litryn_held_text_init(&b->text, allocator);
    TRY(litryn_vector_init(&b->nodes, allocator, sizeof(left_out_node), _Alignof(left_out_node)));
    TRY(litryn_vector_init(&b->problems, allocator, sizeof(litryn_publishing_problem),
                           _Alignof(litryn_publishing_problem)));
    TRY(litryn_vector_init(&b->missing, allocator, sizeof(litryn_publishing_dependency),
                           _Alignof(litryn_publishing_dependency)));
    TRY(litryn_vector_init(&b->text_chunks, allocator, sizeof(litryn_publishing_text_chunks),
                           _Alignof(litryn_publishing_text_chunks)));
    TRY(litryn_vector_init(&b->text_changes, allocator, sizeof(text_change),
                           _Alignof(text_change)));
    TRY(litryn_vector_init(&b->said, allocator, sizeof(said_ref), _Alignof(said_ref)));
    TRY(litryn_publish_said_init(&b->outside, allocator));
    TRY(litryn_publish_asked_init(&b->asked_outside, allocator));
    TRY(litryn_vector_init(&b->islands, allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    return litryn_vector_init(&b->drawn, allocator, sizeof(drawn_picture), _Alignof(drawn_picture));
}

void litryn_publish_builds_destroy(graph_builds *b)
{
    if (b->hidden)
    {
        litryn_deallocate(b->allocator, b->hidden, b->count, 1);
    }
    if (b->told)
    {
        litryn_deallocate(b->allocator, b->told, b->count * sizeof(*b->told), _Alignof(litryn_u32));
    }
    litryn_vector_destroy(&b->nodes);
    litryn_vector_destroy(&b->problems);
    litryn_vector_destroy(&b->missing);
    litryn_publish_text_chunks_destroy(&b->text_chunks);
    litryn_vector_destroy(&b->text_changes);
    litryn_vector_destroy(&b->said);
    litryn_publish_said_destroy(&b->outside);
    litryn_publish_asked_destroy(&b->asked_outside);
    litryn_vector_destroy(&b->islands);
    litryn_vector_destroy(&b->drawn);
    litryn_held_text_destroy(&b->text);
}

static int drawn_order(const void *a, const void *b)
{
    const drawn_picture *x = a;
    const drawn_picture *y = b;
    const int k = strcmp(x->key, y->key);
    return k ? k : (x->order > y->order) - (x->order < y->order);
}

litryn_result litryn_publish_keep_drawn(graph_builds *b, const litryn_publishing *m)
{
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    litryn_vector_clear(&b->drawn);
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        const litryn_publishing_node *n =
            nodes && owners[i].first < owners[i].end ? nodes + owners[i].first : NULL;
        drawn_picture row = {.at = owners[i].whole,
                             .call = n && !n->generated ? n->call : litryn_authored_handle_null(),
                             .used = owners[i].used,
                             .order = i};
        const size_t length = strlen(owners[i].drawn);
        if (length && length < sizeof(row.key))
        {
            memcpy(row.key, owners[i].drawn, length);
            TRY(litryn_vector_append(&b->drawn, &row, 1));
        }
    }
    if (b->drawn.length > 1)
    {
        qsort(b->drawn.data, b->drawn.length, sizeof(drawn_picture), drawn_order);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_stands_for(collector *c, const char *key, litryn_authored_origin at,
                                        bool *out)
{
    const graph_builds *b = c->builds;
    const drawn_picture *rows = b->drawn.data;
    size_t low = 0;
    size_t high = b->drawn.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const bool before = strcmp(rows[middle].key, key) < 0;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    *out = true;
    if (low == b->drawn.length || strcmp(rows[low].key, key) ||
        !litryn_authored_handle_is_valid(rows[low].call) ||
        (rows[low].at.source_entry == at.source_entry && rows[low].at.start == at.start))
    {
        return LITRYN_OK;
    }
    const size_t call = rows[low].call.index;
    if (b->hidden && b->hidden[call])
    {
        *out = !(b->told && b->told[call]); /* What holds it went out: none was wrong with it. */
        return LITRYN_OK;
    }
    return litryn_publish_still_picture(c, rows[low].call, rows[low].used, out);
}

/* What stands in for a problem the graph finds: its class's, but where that is text's (bytes that
 * are none, a call to no command, not in its command's form, or whose Lua fails) an option's: in a
 * value it is that value's error, and out of one, as an option's, the object's or declaration's
 * (LANGUAGE "Problems and their stand-ins"). */
static litryn_problem_class graph_problem_class(litryn_publishing_hint hint)
{
    const litryn_problem_class named =
        litryn_problem_class_of(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint);
    return named == LITRYN_PROBLEM_CLASS_TEXT ? LITRYN_PROBLEM_CLASS_OPTION : named;
}

/* What of node `h` holds `at`: of its children, then of its entries, the first, and its kind; its
 * node null for none. Of the file root's, the one found last and the next are looked at first,
 * since problems come in the order the document is read; a book's root has its files' statements
 * among each other, which are looked at one by one. The answer hangs on that part and on what holds
 * it alone, not on how many stand beside it: a paragraph more in a text leaves what holds a problem
 * in it as it was, and so does another paragraph round it. */
static litryn_result held_by(graph_builds *b, litryn_authored_handle h, bool root,
                             litryn_authored_origin at, litryn_authored_part *out,
                             litryn_authored_kind *kind)
{
    const bool noting = litryn_authored_reads_pause(b->of);
    litryn_authored_node_info n = {0};
    litryn_result r = litryn_authored_result_node(b->of, h, &n);
    const size_t parts = r == LITRYN_OK ? n.child_count + n.entry_count : 0;
    const size_t from = root && at.length && b->statement < parts ? b->statement : 0;
    const size_t near = !root ? 0 : litryn_authored_result_source_count(b->of) > 1 ? parts : 2;
    size_t found = SIZE_MAX;
    for (size_t i = 0; found == SIZE_MAX && i < near && i < parts; ++i)
    {
        const size_t k = i < parts - from ? from + i : i - (parts - from);
        const bool holds = litryn_authored_part_read(b->of, h, &n, k, out) &&
                           litryn_authored_origin_holds(out->at, at);
        found = holds ? k : SIZE_MAX;
    }
    if (found == SIZE_MAX && near < parts)
    {
        found = litryn_authored_part_at(b->of, h, &n, at, out);
    }
    if (found == SIZE_MAX)
    {
        *out = (litryn_authored_part){.node = litryn_authored_handle_null()};
        litryn_authored_reads_resume(b->of, noting, h, LITRYN_ASKED_NODE | LITRYN_ASKED_COUNT);
        return r;
    }
    b->statement = root ? found : b->statement;
    r = litryn_authored_result_node(b->of, out->node, &n);
    *kind = n.kind;
    const bool paragraph = !root && n.kind == LITRYN_AUTHORED_PARAGRAPH;
    litryn_authored_reads_resume(b->of, noting, out->node,
                                 paragraph ? LITRYN_ASKED_HELD
                                           : LITRYN_ASKED_NODE | LITRYN_ASKED_HELD);
    return r;
}

/* What a refusal at `at` leaves out, by its problem's stand-in class (LANGUAGE "Problems and their
 * stand-ins"), found down the nodes holding `at` from the file root: an option, the innermost
 * argument or field of a call or record, or item of a list, holding it, of the innermost call of a
 * body that does (one holding the text that call is in is not what is wrong); a declaration, the
 * root statement holding it; an object, the innermost call of a page tree's body holding it, or
 * option or item whose value is a call holding it (`own:` in `\\let(own: \\path{...})`), else that
 * root statement. Never `stop`, but what holds it. Null when nothing holds it. */
static litryn_result left_out_unit(graph_builds *b, litryn_problem_class kind,
                                   litryn_authored_origin at, bool statements,
                                   litryn_authored_handle stop, litryn_authored_handle *out)
{
    const litryn_authored_result *a = b->of;
    *out = litryn_authored_handle_null();
    litryn_authored_handle h;
    TRY(litryn_authored_result_root_content(a, &h));
    bool statement = true; /* `h`'s children are root statements. */
    bool body = false; /* `h` is a body: a content argument, an option's text or what it holds. */
    litryn_authored_kind held = LITRYN_AUTHORED_CONTENT;
    for (;;)
    {
        litryn_authored_part next;
        litryn_authored_kind next_kind = LITRYN_AUTHORED_CONTENT;
        TRY(held_by(b, h, statement, at, &next, &next_kind));
        if (!litryn_authored_handle_is_valid(next.node) || next.node.index == stop.index)
        {
            return LITRYN_OK; /* `stop` is never its own unit: what holds it is. */
        }
        const bool next_body =
            next.entry ? next.body : body || held == LITRYN_AUTHORED_CONTENT_VALUE;
        if (statement && statements)
        {
            *out = next.node; /* A declaration, and an object's last resort. */
            if (kind == LITRYN_PROBLEM_CLASS_DECLARATION)
            {
                return LITRYN_OK;
            }
            if (kind == LITRYN_PROBLEM_CLASS_OPTION)
            {
                *out = litryn_authored_handle_null();
            }
        }
        else
        {
            const bool argument =
                (next_kind == LITRYN_AUTHORED_BINDING ||
                 next_kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT) &&
                (held == LITRYN_AUTHORED_CONSTRUCT_INVOCATION || held == LITRYN_AUTHORED_RECORD);
            const bool object = kind == LITRYN_PROBLEM_CLASS_OBJECT;
            const bool call = next_kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
            if ((kind == LITRYN_PROBLEM_CLASS_OPTION &&
                 (argument || held == LITRYN_AUTHORED_SEQUENCE)) ||
                (object && call && (next_body || (statements && held == LITRYN_AUTHORED_SEQUENCE))))
            {
                *out = next.node;
            }
            else if (kind == LITRYN_PROBLEM_CLASS_OPTION && call && next_body)
            {
                *out = litryn_authored_handle_null();
            }
            else if (object && call && statements &&
                     (held == LITRYN_AUTHORED_BINDING ||
                      held == LITRYN_AUTHORED_POSITIONAL_ARGUMENT))
            {
                *out = h;
            }
        }
        statement = false;
        body = next_body && next_kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        held = next_kind;
        h = next.node;
    }
}

/* What a refusal at `at` leaves out (left_out_unit) that is not out already: what was refused
 * again though it is out, as an item of a gradient's list or a path's segment, which their readers
 * do not pass over, gives what holds it. */
static litryn_result standing_unit(graph_builds *b, litryn_problem_class kind,
                                   litryn_authored_origin at, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    do
    {
        TRY(left_out_unit(b, kind, at, true, *out, out));
    } while (litryn_authored_handle_is_valid(*out) && b->hidden && b->hidden[out->index]);
    return LITRYN_OK;
}

/* Whether node `h` was left out, with a problem of its own, since this build began. */
static bool out_since(const graph_builds *b, litryn_authored_handle h)
{
    const size_t told = b->told ? b->told[h.index] : 0;
    return told && ((const left_out_node *)b->nodes.data)[told - 1].noted > b->began;
}

/* What holds `at` and went out since this build began, or with `text` the text a page tree's body
 * holds at exactly those bytes (LANGUAGE §3; 3010), which is left out of that body, the page and
 * the rest of it kept: null for none. */
static litryn_result node_at(graph_builds *b, litryn_authored_origin at, bool text,
                             litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle h;
    TRY(litryn_authored_result_root_content(b->of, &h));
    for (bool root = true; !litryn_authored_handle_is_valid(*out); root = false)
    {
        litryn_authored_part next;
        litryn_authored_kind next_kind = LITRYN_AUTHORED_CONTENT;
        TRY(held_by(b, h, root, at, &next, &next_kind));
        if (!litryn_authored_handle_is_valid(next.node))
        {
            return LITRYN_OK;
        }
        h = next.node;
        if (text ? (next_kind == LITRYN_AUTHORED_TEXT || next_kind == LITRYN_AUTHORED_PARAGRAPH) &&
                       next.at.start == at.start && next.at.length == at.length
                 : out_since(b, h))
        {
            *out = h;
        }
    }
    return LITRYN_OK;
}

/* The id two elements share, the subject of the call at `at`, which becomes the id's own place: the
 * smallest thing to leave out, so the later element keeps its text and loses only its id. Null when
 * the call's first argument is no subject within `at`. */
static litryn_result later_id(graph_builds *b, litryn_authored_origin *at,
                              litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle call;
    litryn_authored_node_info n = {0};
    TRY(left_out_unit(b, LITRYN_PROBLEM_CLASS_OBJECT, *at, true, *out, &call));
    if (litryn_authored_handle_is_valid(call))
    {
        TRY(litryn_authored_result_node(b->of, call, &n));
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->of, call, i, &e));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info m;
        litryn_authored_origin o;
        TRY(litryn_authored_result_node(b->of, e.target, &m));
        TRY(litryn_authored_result_whole(b->of, e.target, &o));
        if (m.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && litryn_authored_origin_holds(*at, o))
        {
            *out = e.target;
            *at = o;
        }
        break;
    }
    return LITRYN_OK;
}

/* What the refusal `r`, its problem of the stand-in class `kind`, leaves out that is not out
 * already; null when nothing holds it that is not. Two elements' one id moves its place to the
 * id. */
static litryn_result refused_unit(graph_builds *b, litryn_problem_class kind,
                                  litryn_publishing_report *r, litryn_authored_handle *unit)
{
    *unit = litryn_authored_handle_null();
    if (r->hint == LITRYN_PUBLISHING_HINT_TREE_CHILD)
    {
        TRY(node_at(b, r->origin, true, unit)); /* In a page tree's body, that text alone. */
    }
    else if (r->hint == LITRYN_PUBLISHING_HINT_ELEMENT_ID)
    {
        TRY(later_id(b, &r->origin, unit));
    }
    if (litryn_authored_handle_is_valid(*unit) && !(b->hidden && b->hidden[unit->index]))
    {
        return LITRYN_OK;
    }
    if (kind == LITRYN_PROBLEM_CLASS_OPTION || kind == LITRYN_PROBLEM_CLASS_FILE)
    {
        /* A file's problem is what names the file: an option (a profile's), else what follows. */
        TRY(standing_unit(b, LITRYN_PROBLEM_CLASS_OPTION, r->origin, unit));
        if (litryn_authored_handle_is_valid(*unit))
        {
            return LITRYN_OK;
        }
    }
    /* What is in no option is the object's it is in, a declaration's problem in a page tree's body
     * too, or else the declaration's. */
    return standing_unit(b, LITRYN_PROBLEM_CLASS_OBJECT, r->origin, unit);
}

/* Whether `problem`, which leaves out `unit`, is told where it is already: something of the unit is
 * not written yet or has no place there, or what is refused is the form of a call syntax found
 * something wrong between the options of. */
static litryn_result unfinished_at(graph_builds *b, const litryn_publishing_problem *problem,
                                   litryn_authored_handle unit, bool *unfinished)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->of, unit, &n));
    *unfinished = false;
    if (n.kind == LITRYN_AUTHORED_PARAGRAPH && n.child_count)
    {
        /* Text where none may stand, whatever is wrong in it: but a line that opens with what fits
         * no syntax (a brace too many) is that problem. */
        litryn_authored_handle opens;
        TRY(litryn_authored_result_child(b->of, unit, 0, &opens));
        TRY(litryn_authored_result_node(b->of, opens, &n));
        return n.kind == LITRYN_AUTHORED_INVALID_CONTENT
                   ? litryn_authored_told_within(b->allocator, b->of, opens, false, unfinished)
                   : LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_PARAGRAPH || n.kind == LITRYN_AUTHORED_TEXT)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_told_within(b->allocator, b->of, unit, false, unfinished));
    if (*unfinished || problem->hint != LITRYN_PUBLISHING_HINT_FORM)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle call;
    TRY(left_out_unit(b, LITRYN_PROBLEM_CLASS_OBJECT, problem->origin, true, unit, &call));
    return litryn_authored_handle_is_valid(call)
               ? litryn_authored_told_within(b->allocator, b->of, call, false, unfinished)
               : LITRYN_OK;
}

/* Whether `problem` is the one `earlier` told, in what is now left out: what is refused for an
 * option or item of its own left out (a rectangle without the height written as `2`, a story whose
 * only frame names none) is that option's problem, what names none is that of a part left out, and
 * what is refused again where it was is the same. The whole is left out with it. */
static litryn_result told_before(const graph_builds *b, size_t earlier,
                                 const litryn_publishing_problem *problem, bool *out)
{
    const litryn_publishing_problem *p =
        (const litryn_publishing_problem *)b->problems.data + earlier;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->of, ((const left_out_node *)b->nodes.data)[earlier].node,
                                    &n));
    /* An option is also a call not in its form that was left out of its list, and what syntax
     * names. */
    const bool option =
        n.kind == LITRYN_AUTHORED_BINDING || n.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
        graph_problem_class(p->hint) == LITRYN_PROBLEM_CLASS_OPTION ||
        p->hint == LITRYN_PUBLISHING_HINT_FORM || p->hint == LITRYN_PUBLISHING_HINT_NONE;
    const bool again = p->hint == problem->hint && p->origin.start == problem->origin.start &&
                       p->origin.length == problem->origin.length &&
                       p->origin.source_entry == problem->origin.source_entry;
    const bool unnamed = problem->hint == LITRYN_PUBLISHING_HINT_NONE;
    *out = (option || again || unnamed) &&
           litryn_authored_origin_holds(problem->left_out, p->left_out);
    return LITRYN_OK;
}

/* Makes room to mark nodes as out, none of them out yet. */
static litryn_result out_begin(graph_builds *b)
{
    if (!b->hidden)
    {
        TRY(litryn_allocate(b->allocator, b->count, 1, (void **)&b->hidden));
        memset(b->hidden, 0, b->count);
    }
    return LITRYN_OK;
}

/* Takes the last of `stack`, which is of nodes still to be met, and adds what it holds. */
static litryn_result meet(const graph_builds *b, litryn_vector *stack, litryn_authored_handle *out)
{
    *out = ((const litryn_authored_handle *)stack->data)[--stack->length];
    litryn_authored_node_info n = {0};
    litryn_result r = out->index < b->count ? litryn_authored_result_node(b->of, *out, &n)
                                            : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t i = 0; r == LITRYN_OK && i < n.child_count + n.entry_count; ++i)
    {
        litryn_authored_handle child;
        if (i < n.child_count)
        {
            r = litryn_authored_result_child(b->of, *out, i, &child);
        }
        else
        {
            litryn_authored_entry e;
            r = litryn_authored_result_entry(b->of, *out, i - n.child_count, &e);
            child = e.target;
        }
        if (r == LITRYN_OK && litryn_authored_handle_is_valid(child))
        {
            r = litryn_vector_append(stack, &child, 1);
        }
    }
    return r;
}

/* Marks `h` and everything it holds as out, *part where some of that was already (optional). With
 * `problem`, which leaves it out, *earlier is the first of the problems so far told of a part of it
 * that `problem` is the same one as, their number for none. */
static litryn_result hide(graph_builds *b, litryn_authored_handle h,
                          const litryn_publishing_problem *problem, size_t *earlier, bool *part)
{
    TRY(out_begin(b));
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, b->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r = litryn_vector_append(&stack, &h, 1);
    while (r == LITRYN_OK && stack.length)
    {
        litryn_authored_handle top;
        r = meet(b, &stack, &top);
        if (r != LITRYN_OK)
        {
            break;
        }
        if (part && b->hidden[top.index])
        {
            *part = true;
        }
        b->hidden[top.index] = 1;
        if (problem && b->told && b->told[top.index] && b->told[top.index] - 1 < *earlier)
        {
            bool same = false;
            r = told_before(b, b->told[top.index] - 1, problem, &same);
            *earlier = same ? b->told[top.index] - 1 : *earlier;
        }
    }
    litryn_vector_destroy(&stack);
    return r;
}

/* Whether something `h` holds was left out with a problem of its own. */
static litryn_result out_within(const graph_builds *b, litryn_authored_handle h, bool *out)
{
    *out = false;
    if (!b->told)
    {
        return LITRYN_OK;
    }
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, b->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r = litryn_vector_append(&stack, &h, 1);
    while (r == LITRYN_OK && stack.length && !*out)
    {
        litryn_authored_handle top;
        r = meet(b, &stack, &top);
        *out = r == LITRYN_OK && b->told[top.index] != 0;
    }
    litryn_vector_destroy(&stack);
    return r;
}

/* The picture Lua in text made that `at` is a place of, by the number its places have
 * (litryn_publishing_pictures); NULL for what is written. */
static const litryn_publishing_picture *picture_at(const graph_builds *b, litryn_authored_origin at)
{
    const litryn_publishing_pictures *all = b->pictures;
    const litryn_publishing_picture *p =
        all && at.occurrence && at.occurrence <= all->count ? all->items + at.occurrence - 1 : NULL;
    return p && p->call.source_entry == at.source_entry && p->call.start == at.start ? p : NULL;
}

/* Whether a build refused for a file that is missing or differs from its pin, which the host may
 * still supply. */
static bool missing_file(const litryn_publishing_report *r)
{
    return r->outcome == LITRYN_PUBLISHING_DEPENDENCY &&
           (r->dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING ||
            r->dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_PIN);
}

/* Appends `d`, its texts held in `text`, to `missing` unless a file of that path and kind is
 * there. */
litryn_result litryn_publish_missing_add(litryn_vector *missing, litryn_held_text *text,
                                         const litryn_publishing_dependency *d)
{
    const litryn_publishing_dependency *held = missing->data;
    for (size_t i = 0; i < missing->length; ++i)
    {
        if (held[i].kind == d->kind &&
            !strcmp(held[i].path ? held[i].path : "", d->path ? d->path : ""))
        {
            return LITRYN_OK;
        }
    }
    litryn_publishing_dependency copy = *d;
    TRY(litryn_publishing_dependency_hold(text, d, &copy));
    return litryn_vector_append(missing, &copy, 1);
}

/* Whether syntax found node `h` (`n` its node) missing (a value, an argument between two commas) or
 * in error between options or a record's fields (the point of `(width: 1.)`), or lowering a command
 * where it has no place: it reads as not written, and what found it names it. */
static litryn_result unwritten(const litryn_authored_result *a, litryn_authored_handle h,
                               const litryn_authored_node_info *n, bool *out)
{
    *out = n->kind == LITRYN_AUTHORED_MISSING;
    const bool between =
        n->kind == LITRYN_AUTHORED_INVALID_ARGUMENT || n->kind == LITRYN_AUTHORED_INVALID_FIELD;
    for (size_t i = 0; i < n->issue_count && !*out; ++i)
    {
        litryn_authored_issue issue;
        TRY(litryn_authored_result_issue(a, h, i, &issue));
        *out = litryn_authored_told(&issue) &&
               (between || issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_leave_out_unwritten(collector *c)
{
    graph_builds *b = c->builds;
    litryn_authored_handle root;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_root_content(b->of, &root));
    TRY(litryn_authored_result_node(b->of, root, &n));
    const bool issues =
        n.flags & (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES);
    size_t walk = 0;
    for (said_ref ref; issues && said_next(c, &walk, &ref);)
    {
        const said_node *said = ref.of->nodes + ref.at;
        const litryn_authored_handle h = said->node;
        if (!(said->says & SAID_FAULTY) && said->kind != LITRYN_AUTHORED_MISSING)
        {
            continue;
        }
        /* The walks note what they read of a node that stays. */
        const bool noting = litryn_authored_reads_pause(b->of);
        bool out = false;
        litryn_result r = litryn_authored_result_itself(b->of, h, &n);
        r = r == LITRYN_OK ? unwritten(b->of, h, &n, &out) : r;
        litryn_authored_reads_resume(b->of, noting, h, out ? LITRYN_ASKED_NODE : 0);
        TRY(r);
        if (out)
        {
            TRY(out_begin(b));
            b->hidden[h.index] = 1;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_stands(collector *c, const litryn_publishing_problem *problem)
{
    const litryn_publishing_problem *found = c->standing.data;
    for (size_t k = 0; k < c->standing.length; ++k)
    {
        if (found[k].hint == problem->hint &&
            litryn_authored_origin_same(found[k].origin, problem->origin))
        {
            return LITRYN_OK;
        }
    }
    return litryn_vector_append(&c->standing, problem, 1);
}

litryn_result litryn_publish_about(litryn_held_text *text, const litryn_publishing_dependency *d,
                                   const char **out)
{
    *out = NULL;
    if (d->chain && d->chain[0])
    {
        return litryn_held_text_copy(text, d->chain, out);
    }
    if (d->kind != LITRYN_PUBLISHING_DEPENDENCY_LIBRARY)
    {
        return LITRYN_OK;
    }
    static const char format[] = "%s:%zu:%zu: %s";
    const int length =
        snprintf(NULL, 0, format, d->path, d->line, d->column, d->message ? d->message : "");
    char *made = NULL;
    if (length < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_held_text_make(text, (size_t)length, &made));
    (void)snprintf(made, (size_t)length + 1, format, d->path, d->line, d->column,
                   d->message ? d->message : "");
    *out = made;
    return LITRYN_OK;
}

/* Node `unit` left out for `problem`, unless that is the one told already of a part of it, which
 * then left out all of it; and the file the refusal `r` names, if that is missing. */
static litryn_result unit_out(graph_builds *b, const litryn_publishing_report *r,
                              litryn_authored_handle unit, litryn_publishing_problem problem)
{
    TRY(litryn_authored_result_whole(b->of, unit, &problem.left_out));
    bool unfinished = false;
    TRY(unfinished_at(b, &problem, unit, &unfinished));
    problem.hint = unfinished ? LITRYN_PUBLISHING_HINT_NONE : problem.hint;
    TRY(litryn_publish_about(&b->text, &r->dependency, &problem.about));
    if (!b->told)
    {
        TRY(litryn_allocate(b->allocator, b->count * sizeof(*b->told), _Alignof(litryn_u32),
                            (void **)&b->told));
        memset(b->told, 0, b->count * sizeof(*b->told));
    }
    size_t k = b->problems.length;
    TRY(hide(b, unit, &problem, &k, NULL));
    if (missing_file(r))
    {
        TRY(litryn_publish_missing_add(&b->missing, &b->text, &r->dependency));
    }
    const left_out_node row = {.node = unit, .noted = b->noted + 1};
    if (k < b->problems.length)
    {
        left_out_node *was = (left_out_node *)b->nodes.data + k;
        b->told[was->node.index] = 0;
        *was = row;
        ((litryn_publishing_problem *)b->problems.data)[k].left_out = problem.left_out;
    }
    else
    {
        TRY(litryn_vector_append(&b->nodes, &row, 1));
        TRY(litryn_vector_append(&b->problems, &problem, 1));
        if (problem.hint == LITRYN_PUBLISHING_HINT_LUA_LIMIT &&
            litryn_publishing_problem_told(&problem))
        {
            TRY(litryn_publish_lua_stop(b->lua, r->origin));
        }
    }
    b->told[unit.index] = (litryn_u32)(k + 1);
    b->noted = row.noted;
    return LITRYN_OK;
}

/* The refusal `r` of a picture Lua in text made, `drawn` its row: every call that made it stands
 * in, each with that problem, for one drawing is all of theirs. `*unit` is the one it is refused
 * at. */
static litryn_result picture_out(graph_builds *b, const litryn_publishing_report *r,
                                 const litryn_publishing_picture *drawn,
                                 litryn_authored_handle *unit)
{
    const litryn_publishing_picture *p = drawn;
    while (p > b->pictures->items && p[-1].spelling == drawn->spelling)
    {
        --p;
    }
    for (; p < b->pictures->items + b->pictures->count && p->spelling == drawn->spelling; ++p)
    {
        litryn_publishing_problem problem = {
            .outcome = r->outcome, .hint = r->hint, .origin = p->call, .made = true};
        problem.origin.occurrence = 0;
        litryn_authored_handle call;
        TRY(left_out_unit(b, LITRYN_PROBLEM_CLASS_OBJECT, p->call, false,
                          litryn_authored_handle_null(), &call));
        if (litryn_authored_handle_is_valid(call) && !(b->hidden && b->hidden[call.index]))
        {
            TRY(unit_out(b, r, call, problem));
            *unit = p == drawn ? call : *unit;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_leave_out(graph_builds *b, litryn_publishing_report *r,
                                       litryn_authored_handle *unit)
{
    *unit = litryn_authored_handle_null();
    if (r->hint == LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_picture *drawn = picture_at(b, r->origin);
    if (drawn)
    {
        return picture_out(b, r, drawn, unit);
    }
    /* A refusal naming no problem of its own stands in only where one is named in what it is of,
     * and a call not in its form (3324) always: what holds the bytes is left out, an option, else
     * an object or declaration. */
    const bool unplaced =
        r->hint == LITRYN_PUBLISHING_HINT_NONE || r->hint == LITRYN_PUBLISHING_HINT_FORM;
    const litryn_problem_class kind =
        unplaced ? LITRYN_PROBLEM_CLASS_OPTION : graph_problem_class(r->hint);
    if (kind != LITRYN_PROBLEM_CLASS_OPTION && kind != LITRYN_PROBLEM_CLASS_DECLARATION &&
        kind != LITRYN_PROBLEM_CLASS_OBJECT && kind != LITRYN_PROBLEM_CLASS_FILE)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle out;
    TRY(refused_unit(b, kind, r, &out));
    bool named = r->hint != LITRYN_PUBLISHING_HINT_NONE;
    if (!named && litryn_authored_handle_is_valid(out))
    {
        TRY(litryn_authored_told_within(b->allocator, b->of, out, true, &named));
        if (!named)
        {
            TRY(out_within(b, out, &named));
        }
    }
    if (!named || !litryn_authored_handle_is_valid(out))
    {
        return LITRYN_OK; /* Nothing to leave out, or what holds it is out already. */
    }
    *unit = out;
    return unit_out(b, r, out,
                    (litryn_publishing_problem){
                        .outcome = r->outcome,
                        .hint = r->hint,
                        .option = r->hint == LITRYN_PUBLISHING_HINT_WORD_NAME ? r->option : NULL,
                        .origin = r->origin});
}

/* Every `\\lua` island but the root's first, which holds the document's helpers. */
static litryn_result islands_read(collector *c)
{
    graph_builds *b = c->builds;
    litryn_authored_handle helpers;
    TRY(litryn_publishing_setup(NULL, b->of, &helpers));
    size_t walk = 0;
    for (said_ref ref; said_next(c, &walk, &ref);)
    {
        const said_node *said = ref.of->nodes + ref.at;
        if (said->kind == LITRYN_AUTHORED_LUA)
        {
            litryn_authored_node_info n; /* Noted. */
            TRY(litryn_authored_result_node(b->of, said->node, &n));
            TRY(litryn_authored_handle_equal(said->node, helpers)
                    ? LITRYN_OK
                    : litryn_vector_append(&b->islands, &said->node, 1));
        }
    }
    b->islands_read = true;
    return LITRYN_OK;
}

litryn_result litryn_publish_name_refusal(collector *c)
{
    graph_builds *b = c->builds;
    litryn_publishing_report *r = &c->report;
    /* The root pass names what stands at the root, \\lua chunks included, precisely already. */
    if (!b->text_read || r->hint == LITRYN_PUBLISHING_HINT_ROOT_TEXT ||
        r->hint == LITRYN_PUBLISHING_HINT_ROOT_CONTENT ||
        r->hint == LITRYN_PUBLISHING_HINT_ROOT_CALL || r->hint == LITRYN_PUBLISHING_HINT_ROOT_SETUP)
    {
        return LITRYN_OK;
    }
    if (!b->islands_read)
    {
        TRY(islands_read(c));
    }
    const litryn_authored_handle *islands = b->islands.data;
    for (size_t i = 0; i < b->islands.length; ++i)
    {
        /* Only the island the refusal stands on: another refusal keeps its own hint. */
        litryn_authored_origin o;
        if (!(b->hidden && b->hidden[islands[i].index]) &&
            litryn_authored_result_whole(b->of, islands[i], &o) == LITRYN_OK &&
            o.source_entry == r->origin.source_entry &&
            o.start < r->origin.start + r->origin.length && r->origin.start < o.start + o.length)
        {
            (void)hinted(c, o, LITRYN_PUBLISHING_HINT_NESTED_LUA);
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether `r` is a refusal of the document, which names its problem in the report. */
static bool refused(const collector *c, litryn_result r)
{
    return r == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome >= LITRYN_PUBLISHING_STRUCTURE;
}

/* Whether `at` is in a root `\\let`, whose values are read where they are used, without what of
 * them is out by then (litryn_publish_value_out). */
static litryn_result in_let(collector *c, litryn_authored_origin at, bool *out)
{
    graph_builds *b = c->builds;
    litryn_authored_handle h;
    litryn_authored_part statement;
    litryn_authored_kind statement_kind = LITRYN_AUTHORED_CONTENT;
    *out = false;
    TRY(litryn_authored_result_root_content(b->of, &h));
    TRY(held_by(b, h, true, at, &statement, &statement_kind));
    if (!litryn_authored_handle_is_valid(statement.node))
    {
        return LITRYN_OK;
    }
    const char *command = "";
    bool simple = false;
    if (statement_kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, statement.node, &command, &simple));
    }
    *out = simple && !strcmp(command, "let");
    return LITRYN_OK;
}

litryn_result litryn_publish_left_out_at(collector *c, litryn_authored_origin at, bool *out)
{
    litryn_authored_handle h = litryn_authored_handle_null();
    if (c->builds->noted != c->builds->began)
    {
        TRY(node_at(c->builds, at, false, &h));
    }
    *out = litryn_authored_handle_is_valid(h);
    return LITRYN_OK;
}

/* Whether the report's refusal is in something left out since this build read it, which the next
 * does not read. The unit being read and every value's parts are read from the tree at each
 * reading: a refusal there comes again. */
static litryn_result read_before(collector *c, const litryn_authored_origin *unit, bool *out)
{
    graph_builds *b = c->builds;
    litryn_authored_origin at = c->report.origin;
    litryn_authored_handle h = litryn_authored_handle_null();
    *out = false;
    if (b->noted == b->began)
    {
        return LITRYN_OK;
    }
    if (c->report.hint == LITRYN_PUBLISHING_HINT_ELEMENT_ID)
    {
        TRY(later_id(b, &at, &h)); /* Its element keeps standing. */
    }
    *out = litryn_authored_handle_is_valid(h) && out_since(b, h);
    if (!*out)
    {
        TRY(litryn_publish_left_out_at(c, at, out));
    }
    *out = *out && !(unit && litryn_authored_origin_holds(*unit, at));
    if (*out && unit)
    {
        bool shared = false;
        TRY(in_let(c, at, &shared));
        *out = !shared;
    }
    return LITRYN_OK;
}

/* Leaves out what the report's refusal stands on, unless that is done (`stood_in`). `*known`: it is
 * in something left out since it was read (read_before); `unit` what is read, NULL for rows read
 * before. */
static litryn_result stand_in(collector *c, const litryn_authored_origin *unit, bool *known)
{
    *known = false;
    if (c->stood_in)
    {
        return LITRYN_OK;
    }
    TRY(read_before(c, unit, known));
    litryn_authored_handle out;
    /* Behind a call of Lua without its value, that call is what the build refuses. */
    const bool lua = c->lua_missed && !(c->lua && c->lua->stand_ins) &&
                     c->report.outcome != LITRYN_PUBLISHING_DEPENDENCY;
    if (*known || lua)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_name_refusal(c));
    TRY(litryn_publish_leave_out(c->builds, &c->report, &out));
    c->stood_in = litryn_authored_handle_is_valid(out);
    return c->stood_in ? litryn_authored_result_whole(c->builds->of, out, &c->stood_at) : LITRYN_OK;
}

/* Whether the build goes on past what is refused now. Not while an instance of an artwork is read
 * or a Lua visual's spelling, whose readers move a refusal to where the document has it: to the
 * value its use gave, to the call. */
static bool goes_on(const collector *c)
{
    const artwork_instance *i = c->model->artwork_instances.data;
    return c->authored == c->builds->of &&
           !(c->scope != SIZE_MAX && c->scope < c->model->artwork_instances.length &&
             i[c->scope].owner != i[c->scope].artwork);
}

litryn_result litryn_publish_unit(collector *c, litryn_authored_origin at, graph_reader *read,
                                  litryn_authored_handle h, size_t i)
{
    if (!goes_on(c))
    {
        return read(c, h, i);
    }
    const graph_unit unit = {.at = at, .outer = c->unit};
    graph_mark mark;
    litryn_publish_mark(c, &mark);
    for (;;)
    {
        const size_t noted = c->builds->noted;
        c->unit = &unit;
        const litryn_result r = read(c, h, i);
        c->unit = unit.outer;
        if (!refused(c, r) || c->ended)
        {
            return r;
        }
        TRY(stand_in(c, &at, &c->ended));
        c->ended = c->ended || (c->stood_in && c->builds->noted == noted);
        if (c->ended || !c->stood_in)
        {
            return r; /* Nothing stands in for it: the document is refused. */
        }
        if (!litryn_authored_origin_holds(at, c->stood_at))
        {
            for (const graph_unit *o = unit.outer; o; o = o->outer)
            {
                if (litryn_authored_origin_holds(o->at, c->stood_at))
                {
                    return r; /* To be read again there. */
                }
            }
            bool shared = false;
            TRY(in_let(c, c->stood_at, &shared));
            if (!shared && !litryn_authored_origin_holds(c->stood_at, at))
            {
                c->ended = true;
                return r; /* A declaration read already, whose name others may have. */
            }
        }
        c->stood_in = false;
        litryn_publish_go_back(c, &mark);
        if (litryn_authored_origin_holds(c->stood_at, at))
        {
            return LITRYN_OK; /* It is out with all it holds: nothing of it is left to read. */
        }
    }
}

litryn_result litryn_publish_node_unit(collector *c, graph_reader *read, litryn_authored_handle h,
                                       size_t i)
{
    litryn_authored_origin at;
    return goes_on(c) && litryn_authored_result_whole(c->authored, h, &at) == LITRYN_OK
               ? litryn_publish_unit(c, at, read, h, i)
               : read(c, h, i);
}

litryn_result litryn_publish_past(collector *c, litryn_result r)
{
    if (!refused(c, r) || c->ended || c->stood_in || !goes_on(c))
    {
        return r;
    }
    bool known = false;
    TRY(stand_in(c, NULL, &known));
    if (!known && !c->stood_in)
    {
        return r;
    }
    c->stood_in = false;
    c->report.outcome = LITRYN_PUBLISHING_READY;
    c->report.hint = LITRYN_PUBLISHING_HINT_NONE;
    c->report.dependency = (litryn_publishing_dependency){0};
    return LITRYN_OK;
}

litryn_result litryn_publish_settled(collector *c, size_t noted)
{
    if (c->builds->noted == noted)
    {
        return LITRYN_OK;
    }
    c->report.outcome = LITRYN_PUBLISHING_STRUCTURE;
    c->stood_in = true;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_publish_stage(collector *c, litryn_result r)
{
    return r == LITRYN_OK ? litryn_publish_settled(c, c->builds->began) : r;
}

/* A length option `key` of left-out call `h` written as an exact length, which reads without the
 * graph: false where it is not written so or does not read. */
static litryn_result left_out_length(collector *c, litryn_authored_handle h, const char *key,
                                     int64_t *units, bool *read)
{
    const litryn_authored_result *a = c->authored;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    *read = false;
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_entry(a, h, i, &e));
        TRY(litryn_authored_result_node(a, e.target, &binding));
        litryn_authored_name spelled;
        size_t segments = 0;
        litryn_authored_origin o;
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING ||
            binding.entry_count != 1 ||
            litryn_authored_result_name(a, e.target, &spelled) != LITRYN_OK ||
            litryn_authored_result_name_segment_count(a, spelled, &segments) != LITRYN_OK ||
            segments != 1 || litryn_authored_result_name_segment(a, spelled, 0, &o) != LITRYN_OK ||
            o.length != strlen(key))
        {
            continue;
        }
        char word[16];
        TRY(litryn_authored_result_copy_origin(a, &o, c->model->id, c->model->source, word));
        if (memcmp(word, key, o.length))
        {
            continue;
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(a, e.target, 0, &value));
        litryn_quantity_evaluation q;
        const litryn_result evaluated = litryn_quantity_evaluate(
            c->model->allocator, c->model->source, c->model->id, a, value.target, NULL, &q);
        if (evaluated == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            return evaluated;
        }
        /* What does not read (a value syntax found missing) is not read. */
        *read = evaluated == LITRYN_OK && q.outcome == LITRYN_QUANTITY_EVALUATED &&
                !q.contextual_units && q.value.kind == LITRYN_QUANTITY_LENGTH &&
                !q.value.as.length.em.numerator &&
                litryn_publish_signed_units(q.value.as.length, units) == LITRYN_OK;
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

/* Each left-out object of a declared page's tree is marked there (LANGUAGE "Problems and their
 * stand-ins"): the box its x, y, width and height give, read as exact lengths where they are
 * written so, in what holds it, else the point its x and y give (zero where unread), as the
 * page's coordinates bound it. */
static litryn_result left_out_marks(collector *c)
{
    litryn_publishing *m = c->model;
    const left_out_place *places = c->left_out_places.data;
    litryn_publishing_problem *problems = m->problems.data;
    for (size_t at = 0; c->builds->told && at < c->left_out_places.length; ++at)
    {
        const litryn_authored_handle object = places[at].object;
        const size_t k = c->builds->told[object.index];
        if (!k || problems[k - 1].marked)
        {
            continue; /* Not the whole of what a problem leaves out, or marked where it stood first.
                       */
        }
        static const char *const keys[] = {"x", "y", "width", "height"};
        int64_t v[4] = {0};
        bool read[4];
        for (size_t i = 0; i < 4; ++i)
        {
            /* What cannot be read leaves that length unread: the mark never refuses the graph. */
            const litryn_result r = left_out_length(c, object, keys[i], &v[i], &read[i]);
            if (r == LITRYN_ERROR_OUT_OF_MEMORY)
            {
                return r;
            }
            read[i] = r == LITRYN_OK && read[i];
            v[i] = read[i] ? v[i] : 0;
        }
        const bool box = read[2] && read[3] && v[2] > 0 && v[3] > 0 && v[0] <= INT64_MAX - v[2] &&
                         v[1] <= INT64_MAX - v[3];
        const int64_t corners[4][2] = {{v[0], v[1]},
                                       {box ? v[0] + v[2] : v[0], v[1]},
                                       {v[0], box ? v[1] + v[3] : v[1]},
                                       {box ? v[0] + v[2] : v[0], box ? v[1] + v[3] : v[1]}};
        const litryn_affine content =
            places[at].parent < m->nodes.length
                ? ((const litryn_publishing_node *)m->nodes.data)[places[at].parent].content
                : litryn_affine_identity();
        litryn_i64 bounds[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
        bool placed = true;
        for (size_t i = 0; i < 4 && placed; ++i)
        {
            int64_t x;
            int64_t y;
            placed =
                litryn_affine_apply(&content, corners[i][0], corners[i][1], &x, &y) == LITRYN_OK;
            bounds[0] = placed && x < bounds[0] ? x : bounds[0];
            bounds[1] = placed && y < bounds[1] ? y : bounds[1];
            bounds[2] = placed && x > bounds[2] ? x : bounds[2];
            bounds[3] = placed && y > bounds[3] ? y : bounds[3];
        }
        if (placed)
        {
            problems[k - 1].marked = true;
            problems[k - 1].mark_owner = places[at].owner;
            problems[k - 1].mark_page = problems[k - 1].mark_frame = SIZE_MAX;
            memcpy(problems[k - 1].mark, bounds, sizeof(bounds));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_keep_left_out(collector *c)
{
    graph_builds *b = c->builds;
    litryn_publishing *m = c->model;
    TRY(litryn_vector_append(&m->problems, b->problems.data, b->problems.length));
    litryn_held_text *names = NULL;
    TRY(litryn_held_names_text(&m->names, &names));
    for (size_t k = 0; k < b->problems.length; ++k)
    {
        litryn_publishing_problem *p = (litryn_publishing_problem *)m->problems.data + k;
        TRY(p->about ? litryn_held_text_copy(names, p->about, &p->about) : LITRYN_OK);
    }
    TRY(left_out_marks(c));
    TRY(litryn_vector_append(&m->problems, c->standing.data, c->standing.length));
    m->left_out = b->hidden;
    m->left_out_count = b->hidden ? b->count : 0;
    b->hidden = NULL;
    const litryn_vector *const files[] = {&b->missing, &c->missing};
    for (size_t f = 0; f < 2; ++f)
    {
        const litryn_publishing_dependency *found = files[f]->data;
        for (size_t k = 0; k < files[f]->length; ++k)
        {
            litryn_held_text *text = NULL;
            TRY(litryn_held_names_text(&m->names, &text));
            TRY(litryn_publish_missing_add(&m->missing, text, found + k));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_call_in_text(const litryn_authored_result *authored,
                                             litryn_authored_origin at, litryn_authored_handle *out)
{
    graph_builds b = {.of = authored};
    return left_out_unit(&b, LITRYN_PROBLEM_CLASS_OBJECT, at, false, litryn_authored_handle_null(),
                         out);
}

litryn_result litryn_publishing_call_around(const litryn_authored_result *authored,
                                            litryn_authored_handle call,
                                            litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    graph_builds b = {.of = authored};
    litryn_authored_origin at;
    TRY(litryn_authored_result_whole(authored, call, &at));
    return left_out_unit(&b, LITRYN_PROBLEM_CLASS_OBJECT, at, false, call, out);
}

litryn_result litryn_publishing_option_at(const litryn_publishing *p,
                                          const litryn_authored_result *authored,
                                          litryn_authored_origin at, litryn_authored_handle *out)
{
    TRY(litryn_publishing_call_in_text(authored, at, out));
    if (litryn_authored_handle_is_valid(*out))
    {
        *out = litryn_authored_handle_null();
        return LITRYN_OK;
    }
    graph_builds b = {.of = authored, .hidden = p && p->authored == authored ? p->left_out : NULL};
    return standing_unit(&b, LITRYN_PROBLEM_CLASS_OPTION, at, out);
}

litryn_result litryn_publishing_borrow(litryn_allocator allocator, const litryn_publishing *base,
                                       litryn_publishing **out)
{
    if (!base || base->borrowed || !base->authored || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    graph_builds b = {.allocator = allocator,
                      .of = base->authored,
                      .count = litryn_authored_result_node_count(base->authored)};
    TRY(out_begin(&b));
    if (base->left_out)
    {
        memcpy(b.hidden, base->left_out,
               base->left_out_count < b.count ? base->left_out_count : b.count);
    }
    litryn_publishing *view = NULL;
    const litryn_result r = litryn_publish_view(allocator, base, &view);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(allocator, b.hidden, b.count, 1);
        return r;
    }
    view->left_out = b.hidden;
    view->left_out_count = b.count;
    *out = view;
    return LITRYN_OK;
}

litryn_result litryn_publishing_hide(litryn_publishing *p, litryn_authored_handle node, bool *part)
{
    if (!p || !p->borrowed || !p->left_out || !part)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    graph_builds b = {.allocator = p->allocator,
                      .of = p->authored,
                      .hidden = p->left_out,
                      .count = p->left_out_count};
    *part = false;
    return hide(&b, node, NULL, NULL, part);
}

bool litryn_publishing_omits(const litryn_publishing *p, const litryn_authored_result *authored,
                             litryn_authored_handle h)
{
    return p && p->left_out && authored == p->authored && h.index < p->left_out_count &&
           p->left_out[h.index];
}
