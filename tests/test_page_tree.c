/* The ordered page tree: the one source of paint order, checked as canonical ordered drawing
 * facts rather than export bytes, and the checked actions that edit it. */
#include "graph_problems.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "publishing.h"
#include "test.h"
#include <stdlib.h>
#include <string.h>

/* A graphic's rare parts, read through its view (litryn_publishing_graphic_parts). */
#define GRAPHIC_PARTS(view, g) litryn_publishing_graphic_parts(&(view), (g))

typedef struct value_bytes
{
    char *out;
    size_t size;
    size_t length;
} value_bytes;

static bool keep_bytes(void *user, const void *bytes, size_t length)
{
    value_bytes *t = user;
    if (length >= t->size - t->length)
    {
        return false;
    }
    memcpy(t->out + t->length, bytes, length);
    t->out[t->length += length] = 0;
    return true;
}

/* What a value spells, whole; false when `size` does not hold it. */
static bool value_text(const litryn_stop_table *stops, const litryn_publishing_value *v, char *out,
                       size_t size)
{
    value_bytes t = {.out = out, .size = size};
    return litryn_publishing_value_write(stops, v, keep_bytes, &t);
}

/* Stop `k` of gradient `g`, read in the view's lists. */
#define STOP(view, g, k) (stops_of(&(view), (g))[k])

#define ID ((litryn_source_id){91})
#define PAGE "\\page(p,width:8in,height:9in)"
#define PAGE_WITH(options) "\\page(p,width:8in,height:9in," options ")"
/* A drawn shape has no id (LANGUAGE §3): these rectangles carry a label in a comment, which
 * the helpers below read to name them in paint order and to find their `#N`. */
#define RECT(label) \
    "\\rectangle(-- [" label "]\nx:1in,y:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))"
#define TEXT(id) "\\frame(" id ",x:1in,y:1in,width:2in,height:2in)"

typedef struct doc
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_publishing_report report;
    litryn_publishing_view view;
    litryn_u64 revision;
    const litryn_publishing_occurrences *counts; /* Optional resolved counts for each build. */
} doc;

/* A gradient's stops, read in the graph's lists: a zeroed row, and a failed check, when its handle
 * names no list of its count. */
static const litryn_gradient_stop *stops_of(const litryn_publishing_view *view,
                                            const litryn_gradient *g)
{
    static const litryn_gradient_stop none[16];
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    const bool found =
        litryn_stop_table_gradient(view->stops, g->stops, &stops, &count) && count == g->count;
    CHECK(found);
    return found && count ? stops : none;
}

static void doc_close(doc *d)
{
    litryn_publishing_report_destroy(&d->report);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (doc){0};
}

/* Two lengths written alike, compared by their fields: the bytes between them are padding. */
static bool same_rational(const litryn_quantity_rational *a, const litryn_quantity_rational *b)
{
    return a->numerator == b->numerator && a->denominator == b->denominator &&
           a->negative == b->negative;
}

static bool same_length(const litryn_quantity_length *a, const litryn_quantity_length *b)
{
    return same_rational(&a->absolute, &b->absolute) && same_rational(&a->em, &b->em);
}

static bool doc_build(doc *d)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_publishing_report_destroy(&d->report);
    litryn_authored_result_destroy(d->authored);
    d->report = (litryn_publishing_report){0};
    d->authored = NULL;
    d->revision = litryn_source_revision(d->source);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, d->revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, d->revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, d->source, d->syntax, ID, &d->authored) == LITRYN_OK);
    CHECK((d->counts ? litryn_publishing_build_libraries(a, d->source, ID, d->authored, d->counts,
                                                         NULL, &d->report)
                     : litryn_publishing_build_libraries(a, d->source, ID, d->authored, NULL, NULL,
                                                         &d->report)) == LITRYN_OK);
    graph_first_problem(&d->report);
    if (d->report.result)
    {
        CHECK(litryn_publishing_get(d->report.result, &d->view) == LITRYN_OK);
    }
    return true;
}

static bool doc_open(doc *d, const char *text)
{
    litryn_allocator a = litryn_allocator_system();
    *d = (doc){0};
    CHECK(litryn_source_create(a, text, strlen(text), &d->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d->syntax) == LITRYN_OK);
    return doc_build(d);
}

/* The source bytes, for comparing exact text after an edit. */
static char *doc_text(const doc *d)
{
    const size_t length = litryn_source_length(d->source);
    char *text = malloc(length + 1);
    if (text && litryn_source_copy(d->source, d->revision, 0, length, text) != LITRYN_OK)
    {
        free(text);
        return NULL;
    }
    if (text)
    {
        text[length] = 0;
    }
    return text;
}

static bool doc_is(const doc *d, const char *expected)
{
    char *text = doc_text(d);
    CHECK(text);
    const bool same = !strcmp(text, expected);
    if (!same)
    {
        fprintf(stderr, "source:\n%s\nexpected:\n%s\n", text, expected);
    }
    free(text);
    return same;
}

/* The room these tests give a key: a rectangle's label or `#N`. */
enum
{
    KEY = 64
};

/* A labelled rectangle's label, the comment `-- [label]` opening its option list; empty for none.
 */
static void graphic_label(const doc *d, size_t graphic, char out[KEY])
{
    out[0] = 0;
    const litryn_authored_origin w = d->view.graphics[graphic].whole;
    char text[KEY + 8] = {0};
    const size_t n = w.length < sizeof(text) - 1 ? w.length : sizeof(text) - 1;
    if (litryn_source_copy(d->source, d->revision, w.start, n, text) != LITRYN_OK ||
        strncmp(text, "(-- [", 5))
    {
        return;
    }
    const char *end = strstr(text + 5, "]\n");
    if (end)
    {
        memcpy(out, text + 5, (size_t)(end - text - 5));
        out[end - text - 5] = 0;
    }
}

/* A key in a request: an id, or a rectangle's label, which becomes its `#N`. */
static void label_key(const doc *d, char key[KEY])
{
    for (size_t i = 0; key[0] && key[0] != '#' && i < d->view.graphic_count; ++i)
    {
        char label[KEY];
        graphic_label(d, i, label);
        if (!strcmp(label, key))
        {
            snprintf(key, KEY, "#%zu", d->view.graphics[i].node);
            return;
        }
    }
}

/* Canonical ordered drawing facts of one page: leaf rows, in paint order, joined with spaces.
 * Group rows take no part: a group is not a drawing. */
static bool drawn(const doc *d, size_t page, const char *expected)
{
    char facts[1024] = {0};
    size_t used = 0;
    unsigned next = 0;
    for (size_t i = 0; i < litryn_publishing_page_at(d->view.order, page).layer_count; ++i)
    {
        const litryn_publishing_layer local = litryn_publishing_layer_at(&d->view, page, i);
        const litryn_publishing_layer *l = &local;
        const char *name = NULL;
        char used_name[KEY + 2];
        switch (l->kind)
        {
            case LITRYN_PUBLISHING_LAYER_FRAME:
            case LITRYN_PUBLISHING_LAYER_REGION:
                name = litryn_publishing_frame_at(d->view.order, l->object).id;
                CHECK(litryn_publishing_frame_at(d->view.order, l->object).paint == l->paint);
                break;
            case LITRYN_PUBLISHING_LAYER_GRAPHIC:
                graphic_label(d, l->object, used_name);
                name = used_name;
                CHECK(d->view.graphics[l->object].paint == l->paint);
                break;
            case LITRYN_PUBLISHING_LAYER_IMAGE:
                name = d->view.images[l->object].id;
                CHECK(d->view.images[l->object].paint == l->paint);
                break;
            case LITRYN_PUBLISHING_LAYER_ITEM:
            {
                const litryn_publishing_copy copy =
                    litryn_publishing_copy_at(d->view.order, l->object);
                litryn_spelling id;
                litryn_spelling_init(&id, litryn_allocator_system());
                CHECK(litryn_publishing_story_id(d->view.order, copy.story, &id) == LITRYN_OK &&
                      id.length < sizeof(used_name));
                memcpy(used_name, id.bytes, id.length + 1);
                litryn_spelling_destroy(&id);
                name = used_name;
                CHECK(litryn_publishing_frame_at(d->view.order, copy.frame).paint == l->paint);
                break;
            }
            case LITRYN_PUBLISHING_LAYER_INSTANCE:
                /* A use paints its artwork's graphics: `[artwork]`, or one layer's part of an
                 * artwork painting on several, `[artwork/layer]`. */
                if (l->part == LITRYN_PUBLISHING_LAYER_DEFAULT)
                {
                    snprintf(used_name, sizeof(used_name), "[%s]",
                             d->view.placements[l->object].artwork_id);
                }
                else
                {
                    CHECK(l->part < d->view.document_layer_count);
                    snprintf(used_name, sizeof(used_name), "[%.20s/%.20s]",
                             d->view.placements[l->object].artwork_id,
                             d->view.document_layers[l->part]);
                }
                name = used_name;
                break;
            default:
                continue;
        }
        /* Flattened indices are dense and derived, whatever the source said. */
        CHECK(l->paint == next);
        ++next;
        used += (size_t)snprintf(facts + used, sizeof(facts) - used, "%s%s", used ? " " : "", name);
    }
    if (strcmp(facts, expected))
    {
        fprintf(stderr, "page %zu paints [%s], expected [%s]\n", page, facts, expected);
        return false;
    }
    return true;
}

/* The unordered geometry of one page's graphics: an edit that restacks must not move them. */
static bool same_coordinates(const doc *a, const doc *b)
{
    CHECK(a->view.graphic_count == b->view.graphic_count);
    CHECK(a->view.frame_count == b->view.frame_count);
    for (size_t i = 0; i < a->view.graphic_count; ++i)
    {
        size_t found = SIZE_MAX;
        char mine[KEY];
        graphic_label(a, i, mine);
        for (size_t k = 0; k < b->view.graphic_count; ++k)
        {
            char theirs[KEY];
            graphic_label(b, k, theirs);
            if (!strcmp(mine, theirs))
            {
                found = k;
            }
        }
        CHECK(found != SIZE_MAX);
        /* Field by field: a rational's padding bytes are not part of its value. */
        for (size_t l = 0;
             l < sizeof(a->view.graphics[i].lengths) / sizeof(a->view.graphics[i].lengths[0]); ++l)
        {
            const litryn_quantity_length x = a->view.graphics[i].lengths[l];
            const litryn_quantity_length y = b->view.graphics[found].lengths[l];
            CHECK(x.absolute.numerator == y.absolute.numerator &&
                  x.absolute.denominator == y.absolute.denominator &&
                  x.absolute.negative == y.absolute.negative && x.em.numerator == y.em.numerator &&
                  x.em.denominator == y.em.denominator && x.em.negative == y.em.negative);
        }
    }
    return true;
}

typedef struct action
{
    litryn_publishing_tree_action_kind kind;
    const char *ids[8];
    const char *target, *before, *name;
    litryn_quantity_length dx, dy;
} action;

/* A request's names, as these tests write them; the request points into it. */
typedef struct names
{
    char ids[8][KEY], target[KEY], before[KEY], name[KEY];
    const char *list[8];
} names;

/* Every key of a request that is a rectangle's label, as its `#N`. */
static void labelled(const doc *d, litryn_publishing_tree_request *q, names *n)
{
    for (size_t i = 0; i < q->count; ++i)
    {
        label_key(d, n->ids[i]);
    }
    label_key(d, n->target);
    label_key(d, n->before);
}

static litryn_publishing_tree_request request_of(const action *a, names *n)
{
    *n = (names){0};
    for (size_t i = 0; i < 8; ++i)
    {
        n->list[i] = n->ids[i];
    }
    litryn_publishing_tree_request q = {.action = a->kind,
                                        .ids = n->list,
                                        .target = n->target,
                                        .before = n->before,
                                        .name = n->name,
                                        .dx = a->dx,
                                        .dy = a->dy};
    q.dx.absolute.denominator = q.dx.absolute.denominator ? q.dx.absolute.denominator : 1;
    q.dx.em.denominator = 1;
    q.dy.absolute.denominator = q.dy.absolute.denominator ? q.dy.absolute.denominator : 1;
    q.dy.em.denominator = 1;
    for (; q.count < 8 && a->ids[q.count]; ++q.count)
    {
        snprintf(n->ids[q.count], KEY, "%s", a->ids[q.count]);
    }
    snprintf(n->target, KEY, "%s", a->target ? a->target : "");
    snprintf(n->before, KEY, "%s", a->before ? a->before : "");
    snprintf(n->name, KEY, "%s", a->name ? a->name : "");
    return q;
}

/* The k-th group of the graph in source order as `#N`: a group has no id (LANGUAGE §3), so it
 * is node N of its revision. Recomputed after each rebuild; NULL past the last group. */
static const char *group_key(const doc *d, size_t k)
{
    static char keys[8][24];
    static size_t next;
    for (size_t i = 0; i < d->view.node_count; ++i)
    {
        if (d->view.nodes[i].kind == LITRYN_PUBLISHING_NODE_GROUP && !k--)
        {
            char *key = keys[next++ % 8];
            snprintf(key, sizeof(keys[0]), "#%zu", i);
            return key;
        }
    }
    return NULL;
}

/* Apply one action and rebuild: one transaction, as the session commits it. */
static bool accepted(doc *d, action a)
{
    names ids;
    litryn_publishing_tree_request q = request_of(&a, &ids);
    labelled(d, &q, &ids);
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_STALE;
    const litryn_result r =
        litryn_publishing_tree_action(litryn_allocator_system(), d->report.result, d->source, ID,
                                      d->revision, &q, &plan, &refusal);
    if (r != LITRYN_OK)
    {
        fprintf(stderr, "action %u refused: result %d reason %d\n", (unsigned)a.kind, (int)r,
                (int)refusal);
        return false;
    }
    CHECK(refusal == LITRYN_PUBLISHING_TREE_ACCEPTED);
    CHECK(litryn_source_apply(d->source, d->revision, plan.edits.data, plan.edits.length) ==
          LITRYN_OK);
    litryn_publishing_arrange_plan_destroy(&plan);
    CHECK(doc_build(d));
    CHECK(d->report.outcome == LITRYN_PUBLISHING_READY);
    return true;
}

/* A refusal changes nothing: no plan, no bytes, and the stated reason. */
static bool refused(doc *d, action a, litryn_publishing_tree_refusal expected)
{
    names ids;
    litryn_publishing_tree_request q = request_of(&a, &ids);
    labelled(d, &q, &ids);
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    char *before = doc_text(d);
    CHECK(before);
    const litryn_result r =
        litryn_publishing_tree_action(litryn_allocator_system(), d->report.result, d->source, ID,
                                      d->revision, &q, &plan, &refusal);
    if (refusal != expected)
    {
        fprintf(stderr, "reason %d, expected %d\n", (int)refusal, (int)expected);
    }
    CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT && refusal == expected);
    CHECK(!plan.edits.data && !plan.bytes.data);
    CHECK(doc_is(d, before));
    free(before);
    return true;
}

static bool outcome_is(const char *text, litryn_publishing_outcome outcome,
                       litryn_publishing_hint hint)
{
    doc d;
    CHECK(doc_open(&d, text));
    if (d.report.outcome != outcome || d.report.hint != hint)
    {
        fprintf(stderr, "outcome %d hint %d at %zu: %s\n", (int)d.report.outcome,
                (int)d.report.hint, d.report.origin.start, text);
        return false;
    }
    doc_close(&d);
    return true;
}

/* LANGUAGE §12 "Names": a bare name is the word of the option it stands in when that option takes
 * it, else a declared name; so a `\let` or an artwork input named like a word of an option that
 * reads a value of its kind is an error at its name, and any other name, a style's among them, is
 * free. Each case's offending name is spelled `@` in the source, its offset the origin.
 */
static bool word_names(void)
{
    static const struct
    {
        const char *source;
        bool refused;
    } cases[] = {
        {"\\let(@black:(r:1,g:2,b:3))\n", true},
        {"\\let(@paper:(r:1,g:2,b:3))\n", true},
        {"\\let(@white:\\linear-gradient([(r:1,g:2,b:3),(r:3,g:2,b:1)]))\n", true},
        {"\\let(@all:2)\n", true},
        {"\\let(ink:5mm,@text:30mm)\n", true},
        {"\\let(@bounds:\\ellipse(width:1in,height:1in))\n", true},
        {"\\artwork(tag,inputs:(@black:(r:1,g:2,b:3))){\\rectangle(x:0in,y:0in,width:1in,"
         "height:1in,fill:black)}\n",
         true},
        {"\\artwork(tag,inputs:(@butt:\\choice([round,square]))){\\line(x:0in,y:0in,to:(x:1in,"
         "y:0in),stroke:(paint:black,width:1pt,cap:butt))}\n",
         true},
        /* A name of another kind than the option reads is free, and the option reads its word. */
        {"\\let(black:5mm,center:5mm,round:2mm,length:2mm,all:2mm,text:(r:1,g:2,b:3))\n"
         "\\style(s,fill:black,align:center,span:all,box-width:text)\n"
         "\\page(p,width:4in,height:4in){\\rectangle(x:0in,y:0in,width:round,height:black,"
         "fill:black,stroke:(paint:text,cap:round))}\n\\paginate(body,columns:2){\\block(s){x}}\n",
         false},
        {"\\style(title,font-size:9pt)\n\\style(small,font-size:9pt)\n\\style(left,italic:true)\n"
         "\\paginate(body){\\heading(intro){x}\\block(title){y \\ref(intro,show:title)}"
         "\\format(small){z}\\format(left){w}}\n",
         false},
        {"\\artwork(tag,inputs:(round:2mm,label:\"x\",center:\\choice([info,warn]))){\\rectangle("
         "x:0in,y:0in,width:round,height:1in,fill:black)}\n",
         false},
        /* Other names are read wherever their value is taken, a paint's beside its words. */
        {"\\let(ink:(r:1,g:2,b:3),gap:5mm)\n\\page(p,width:4in,height:4in){\\rectangle(x:0in,"
         "y:0in,width:gap,height:1in,fill:ink,stroke:(paint:ink,cap:round))}\n",
         false},
        /* A choice of names is of values, a choice of words of words. */
        {"\\let(narrow:2mm,wide:4mm)\n\\artwork(tag,inputs:(size:\\choice([narrow,wide]))){"
         "\\rectangle(x:0in,y:0in,width:size,height:1in,fill:black)}\n\\page(p,width:4in,"
         "height:4in){\\tag(size:wide)}\n",
         false},
        {"\\artwork(tag,inputs:(ends:\\choice([butt,round]))){\\line(x:0in,y:0in,to:(x:1in,"
         "y:0in),stroke:(paint:black,width:1pt,cap:ends))}\n\\page(p,width:4in,height:4in){"
         "\\tag(ends:round)}\n",
         false},
        /* An element's id, an artwork's and a library's name are no declared value. */
        {"\\paginate(body){\\heading(center){x}}\n", false},
        {"\\artwork(bar){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n", false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[1024];
        const char *at = strchr(cases[i].source, '@');
        const size_t offset = at ? (size_t)(at - cases[i].source) : 0;
        CHECK(strlen(cases[i].source) < sizeof(source));
        if (at)
        {
            memcpy(source, cases[i].source, offset);
            strcpy(source + offset, at + 1);
        }
        else
        {
            strcpy(source, cases[i].source);
        }
        doc d;
        CHECK(doc_open(&d, source));
        const bool refused = d.report.outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
                             d.report.hint == LITRYN_PUBLISHING_HINT_WORD_NAME;
        if (refused != cases[i].refused || (refused && d.report.origin.start != offset) ||
            (!refused && d.report.outcome != LITRYN_PUBLISHING_READY))
        {
            fprintf(stderr, "case %zu: outcome %d hint %d at %zu\n", i, (int)d.report.outcome,
                    (int)d.report.hint, d.report.origin.start);
            return false;
        }
        doc_close(&d);
    }
    puts("PASS a declared name is refused only where an option reading its kind takes it as a "
         "word, which that option then reads");
    return true;
}

static bool sibling_order_is_paint_order(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(s,through:[t]){x}\n" PAGE
                       "{\n  " RECT("z") "\n  " TEXT("t") "\n  " RECT("a") "\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    /* No identifier tie-breaking: z, the alphabetical last, paints first. */
    CHECK(drawn(&d, 0, "z t a"));
    doc_close(&d);
    CHECK(doc_open(&d, "\\story(s,through:[t]){x}\n" PAGE
                       "{\n  " RECT("a") "\n  " TEXT("t") "\n  " RECT("z") "\n}\n"));
    CHECK(drawn(&d, 0, "a t z"));
    doc_close(&d);
    return true;
}

static bool groups_are_contiguous_and_empty_ones_paint_nothing(void)
{
    doc d;
    CHECK(doc_open(&d, PAGE "{\n" RECT("a") "\n\\group{\n" RECT("b") "\n\\group{\n" RECT(
                           "c") "\n}\n\\group{}\n" RECT("d") "\n}\n" RECT("e") "\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "a b c d e"));
    /* Containment is the node table: the first group holds exactly its subtree. */
    const litryn_publishing_node *n = d.view.nodes;
    size_t g = 0;
    while (n[g].kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        ++g;
    }
    CHECK(n[g].leaves == 3 && n[g + 2].parent == g && n[g + 3].parent == g + 2 &&
          n[g + 1].depth == 1);
    doc_close(&d);
    return true;
}

static bool object_placement_diagnoses(void)
{
    CHECK(outcome_is(PAGE "\n" RECT("g"), LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_COMMAND_PLACE));
    CHECK(outcome_is("\\group{}", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_COMMAND_PLACE));
    CHECK(outcome_is(PAGE "{prose}", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_TREE_CHILD));
    /* A designed page has no first page: `first:` written on one is its own problem. */
    CHECK(outcome_is("\\artwork(a){" RECT("g") "}\n" PAGE_WITH("decorations:(first:[a])"),
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_DECORATION_FIRST));
    CHECK(outcome_is("\\artwork(a){" RECT("g") "}\n"
                                               "\\paginate(s,decorations:(left:[a])){x}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_DECORATION_KEY));
    CHECK(outcome_is("\\paginate(s,decorations:[missing]){x}", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_ARTWORK_UNKNOWN));
    /* A frame on a page written in a paginate's text belongs to a story's through: list. */
    CHECK(outcome_is("\\paginate(s){x\n"
                     "\n"
                     "\\page(w){\n"
                     "\\frame(f,x:1in,y:1in,width:4in,height:1in)\n"
                     "}\n"
                     "}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_FRAME_OWNER));
    /* Depth is bounded, with its own reason. */
    char deep[2048] = PAGE "{";
    for (int i = 0; i < LITRYN_PUBLISHING_GROUP_DEPTH + 1; ++i)
    {
        snprintf(deep + strlen(deep), sizeof(deep) - strlen(deep), "%s", "\\group{");
    }
    CHECK(outcome_is(strcat(deep, "}}}}}}}}}}}}}}}}}}"), LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_GROUP_DEPTH));
    return true;
}

/* A paginate decorated with a background and repeated text. */
#define SHARED \
    "\\artwork(q){\\frame(n,x:1in,y:8in,width:1in,height:1in){F}}\n" \
    "\\artwork(back){" RECT("bg") "}\n" \
                                  "\\paginate(b,decorations:[back,q]){x}\n"

/* A generated page paints its decorations, then its text; a page written in the text paints the
 * paginate's decorations, then its own body, unless it names decorations of its own. */
static bool generated_page_paints_decorations_then_text(void)
{
    doc d;
    CHECK(doc_open(
        &d, "\\artwork(q){\\frame(n,x:1in,y:8in,width:1in,height:1in){F}}\n"
            "\\artwork(back){" RECT("bg") "}\n"
                                          "\\paginate(b,decorations:[back,q]){x\n"
                                          "\n"
                                          "\\page(w){" RECT("over") "\n" RECT("under") "}\n"
                                                                                       "\n"
                                                                                       "y}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(d.view.page_count == 2);
    CHECK(drawn(&d, 0, "[back] [q] @@b/1/q/n @b/1"));
    CHECK(drawn(&d, 1, "[back] [q] @w/q/n over under"));
    /* A decoration is its owner's list entry: no tree action takes it. */
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        if (d.view.nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE && !d.view.nodes[i].id[0])
        {
            char subject[32];
            snprintf(subject, sizeof(subject), "#%zu", i);
            CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {subject}},
                          LITRYN_PUBLISHING_TREE_DERIVED));
            CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {subject}},
                          LITRYN_PUBLISHING_TREE_DERIVED));
        }
    }
    /* The written page's body is ordered like any page's. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"over"}}));
    CHECK(drawn(&d, 1, "[back] [q] @w/q/n under over"));
    doc_close(&d);
    CHECK(doc_open(&d,
                   "\\artwork(back){" RECT("bg") "}\n"
                                                 "\\paginate(b,decorations:[back]){x\n"
                                                 "\n"
                                                 "\\page(w,decorations:none){" RECT("over") "}\n"
                                                                                            "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && drawn(&d, 1, "over"));
    doc_close(&d);
    return true;
}

/* \document's page settings are every producer's defaults: a paginate or page takes what it does
 * not say, a margin record merges by edge, and decorations merge by key (LANGUAGE §4 rule 6,
 * §7). An inherited `first:` does not apply to a designed page. */
static bool document_defaults(void)
{
    doc d;
    CHECK(doc_open(&d, "\\document(size:a5,margin:(top:1in),columns:2,"
                       "decorations:(first:[a],rest:[b]))\n"
                       "\\artwork(a){" RECT(
                           "ga") "}\n"
                                 "\\artwork(b){" RECT(
                                     "gb") "}\n"
                                           "\\artwork(c){" RECT(
                                               "gc") "}\n"
                                                     "\\paginate(t,margin:(left:2in)){x}\n"
                                                     "\\paginate(u,decorations:(rest:[c])){y}\n"
                                                     "\\page(p)\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    const litryn_quantity_length *t = d.view.sequences[0].lengths;
    CHECK(t[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute.numerator == 740 &&
          t[LITRYN_PUBLISHING_MARGIN_TOP].absolute.numerator == 1 &&
          t[LITRYN_PUBLISHING_MARGIN_LEFT].absolute.numerator == 2 &&
          t[LITRYN_PUBLISHING_MARGIN_RIGHT].absolute.numerator == 185 &&
          d.view.sequences[0].columns == 2);
    CHECK(drawn(&d, 0, "[a] @t/1"));
    CHECK(drawn(&d, 1, "[a] @u/1"));
    CHECK(drawn(&d, 2, "[b]"));
    CHECK(litryn_publishing_page_definition_at(d.view.order, 2)->paper->width.absolute.numerator ==
          740);
    doc_close(&d);
    /* `rest` there is u's own: its first page keeps the document's `first`. */
    const unsigned counts[] = {1, 2};
    const litryn_publishing_occurrences resolved = {.counts = counts, .count = 2};
    CHECK(doc_open(&d, "\\document(decorations:(first:[a],rest:[b]))\n"
                       "\\artwork(a){" RECT(
                           "ga") "}\n"
                                 "\\artwork(b){" RECT(
                                     "gb") "}\n"
                                           "\\artwork(c){" RECT(
                                               "gc") "}\n"
                                                     "\\paginate(t){x}\n"
                                                     "\\paginate(u,decorations:(rest:[c])){y}\n"));
    d.counts = &resolved;
    CHECK(doc_build(&d));
    CHECK(drawn(&d, 1, "[a] @u/1") && drawn(&d, 2, "[c] @u/2"));
    doc_close(&d);
    /* Without a document paper, a designed page writing none is A4, 210 by 297 mm. */
    CHECK(
        doc_open(&d, "\\page(p)\n") && d.report.outcome == LITRYN_PUBLISHING_READY &&
        d.view.page_count == 1 &&
        litryn_publishing_page_definition_at(d.view.order, 0)->paper->width.absolute.numerator ==
            1050 &&
        litryn_publishing_page_definition_at(d.view.order, 0)->paper->width.absolute.denominator ==
            127);
    doc_close(&d);
    puts("PASS document defaults: paper, margins by edge, columns and decorations by key");
    return true;
}

static bool length_is(litryn_quantity_length q, litryn_u64 numerator, litryn_u64 denominator)
{
    return q.absolute.numerator == numerator && q.absolute.denominator == denominator;
}

/* `area:` sizes and places a frame or rectangle to a box of its page: the trim, the trim and its
 * bleed, or the trim less its margins (LANGUAGE §5). In a decoration's artwork each page it is
 * on gives the box; an artwork used by name takes none. Its geometry is the page's, so nothing
 * moves it. */
static bool area_boxes(void)
{
    doc d;
    CHECK(doc_open(&d,
                   "\\artwork(edge){\\rectangle(-- [m]\narea:margins,fill:(r:1,g:2,b:3))}\n"
                   "\\paginate(t,width:6in,height:9in,margin:(left:1in),decorations:[edge]){x}\n"
                   "\\page(p,width:4in,height:4in,bleed:0.25in,margin:0.5in){\n"
                   "\\rectangle(-- [bg]\narea:bleed,fill:(r:1,g:2,b:3))\n"
                   "\\ellipse(-- [pg]\narea:page,fill:(r:1,g:2,b:3))\n"
                   "\\frame(f,area:margins)\n"
                   "}\n"
                   "\\story(s,through:[f]){Text.}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    const litryn_publishing_graphic *bg = NULL, *pg = NULL;
    for (size_t i = 0; i < d.view.graphic_count; ++i)
    {
        char label[KEY];
        graphic_label(&d, i, label);
        bg = !strcmp(label, "bg") ? &d.view.graphics[i] : bg;
        pg = !strcmp(label, "pg") ? &d.view.graphics[i] : pg;
    }
    /* An ellipse takes its box as a rectangle does. */
    CHECK(bg && pg && bg->area == LITRYN_PUBLISHING_AREA_BLEED &&
          pg->area == LITRYN_PUBLISHING_AREA_PAGE && pg->kind == LITRYN_PUBLISHING_ELLIPSE);
    CHECK(bg->lengths[0].absolute.negative && bg->lengths[0].absolute.numerator == 1 &&
          bg->lengths[0].absolute.denominator == 4 && bg->lengths[2].absolute.numerator == 9 &&
          bg->lengths[2].absolute.denominator == 2);
    CHECK(!pg->lengths[0].absolute.numerator && pg->lengths[2].absolute.numerator == 4);
    const litryn_publishing_frame *f = litryn_publishing_frame_at(d.view.order, 0).definition;
    CHECK(f->area == LITRYN_PUBLISHING_AREA_MARGINS && f->lengths[0].absolute.numerator == 1 &&
          f->lengths[0].absolute.denominator == 2 && f->lengths[2].absolute.numerator == 3);
    /* The decoration's margins box is the paginate page's: x 1in, width 6 - 1 - 0.75 in. */
    bool seen = false;
    for (size_t i = 0; i < d.view.placement_override_count; ++i)
    {
        const litryn_publishing_placement_override *o = &d.view.placement_overrides[i];
        const litryn_publishing_node *leaf = &d.view.nodes[o->target];
        char label[KEY] = {0};
        if (leaf->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            graphic_label(&d, leaf->object, label);
        }
        if (!strcmp(label, "m"))
        {
            seen = o->specified == 0xfu && o->lengths[0].absolute.numerator == 1 &&
                   o->lengths[2].absolute.numerator == 17 &&
                   o->lengths[2].absolute.denominator == 4;
        }
    }
    CHECK(seen);
    /* Nothing moves a leaf placed by `area:`. */
    const litryn_quantity_length half = {.absolute = {1, 2, false}, .em = {0, 1, false}};
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {"bg"}, .dx = half},
                  LITRYN_PUBLISHING_TREE_RELATIONSHIP));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {"f"}, .dx = half},
                  LITRYN_PUBLISHING_TREE_RELATIONSHIP));
    doc_close(&d);
    /* A header's and a footer's: as wide as the text, two thirds of the margin from the trim, so a
     * third of it from the text; a decoration's on each page's own paper and side. */
    CHECK(doc_open(&d, "\\artwork(band){\\rectangle(area:header,fill:(r:1,g:2,b:3))}\n"
                       "\\document(binding:left,margin:(top:1.5in,bottom:0.75in,inside:1in,"
                       "outside:0.5in),decorations:[band])\n"
                       "\\paginate(t,width:6in,height:9in){x}\n"
                       "\\page(p,width:4in,height:5in){\\frame(f,area:footer){y}}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.placement_override_count == 4);
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_publishing_placement_override *o = &d.view.placement_overrides[i];
        const bool left = o->side == LITRYN_PUBLISHING_SIDE_LEFT;
        CHECK(left || o->side == LITRYN_PUBLISHING_SIDE_RIGHT);
        CHECK(length_is(o->lengths[0], 1, left ? 2 : 1) && !o->lengths[1].absolute.numerator &&
              length_is(o->lengths[2], i < 2 ? 9 : 5, 2) && length_is(o->lengths[3], 1, 1));
    }
    size_t foot = 0;
    while (foot < d.view.frame_count &&
           strcmp(litryn_publishing_frame_at(d.view.order, foot).id, "f"))
        ++foot;
    /* On page 2, a left page: its outside is its left edge. */
    CHECK(foot < d.view.frame_count &&
          length_is(litryn_publishing_frame_at(d.view.order, foot).definition->lengths[0], 1, 2) &&
          length_is(litryn_publishing_frame_at(d.view.order, foot).definition->lengths[1], 9, 2) &&
          length_is(litryn_publishing_frame_at(d.view.order, foot).definition->lengths[2], 5, 2) &&
          length_is(litryn_publishing_frame_at(d.view.order, foot).definition->lengths[3], 1, 2));
    doc_close(&d);
    /* A box beside geometry, no box by that name, a line, or an artwork used by name. */
    CHECK(outcome_is(PAGE_WITH("bleed:0in") "{\\rectangle(x:0in,area:page,"
                                            "fill:(r:1,g:2,b:3))}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    CHECK(outcome_is(PAGE "{\\rectangle(area:spine,fill:(r:1,g:2,b:3))}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    /* A line has no box: `area:` is no option of it. An ellipse takes one as a rectangle does. */
    CHECK(outcome_is(PAGE "{\\line(x:0in,y:0in,to:(x:1in,y:1in),area:page)}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION));
    CHECK(outcome_is(PAGE "{\\ellipse(area:page,x:0in,fill:(r:1,g:2,b:3))}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    CHECK(outcome_is("\\artwork(a){\\rectangle(area:page,fill:(r:1,g:2,b:3))}\n"
                     "\\page(p,width:8in,height:9in){\\a(x:1in)}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    puts("PASS area: page, bleed, margins, header and footer boxes, per decoration page, never "
         "moved");
    return true;
}

/* Document layers (LANGUAGE §7): declared bottom first, a top-level child of a page or artwork
 * names its layer, the children follow the declared order, and paint goes layer by layer: a
 * decoration in its artwork's layer, a paginate's text in its own or the default. */
#define LAYERS "\\document(layers:[background,text,notes],default-layer:text)\n"

static bool document_layers(void)
{
    doc d;
    CHECK(doc_open(&d, LAYERS "\\artwork(wash){\\group(layer:background){" RECT(
                           "w") "}}\n"
                                "\\artwork(stamp){\\group(layer:notes){" RECT(
                                    "s") "}}\n"
                                         "\\paginate(t,decorations:[stamp,wash]){x}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    /* The stamp is listed first but sits on the notes layer, above the text. */
    CHECK(drawn(&d, 0, "[wash] @t/1 [stamp]"));
    doc_close(&d);
    CHECK(doc_open(&d, LAYERS "\\artwork(wash){\\group(layer:background){" RECT(
                           "w") "}}\n"
                                "\\paginate(t,layer:notes,decorations:[wash]){x}\n" PAGE
                                "{\\group(layer:background){" RECT("a") "}\n" RECT(
                                    "b") "\n"
                                         "\\group(layer:notes){" RECT("c") "}}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "[wash] @t/1"));
    CHECK(drawn(&d, 1, "a b c"));
    doc_close(&d);
    /* An artwork painting on several layers paints each top-level child in its own layer, its
     * text too, around the page's text; with no layer of its own a child is in the default. */
    CHECK(doc_open(&d, LAYERS "\\artwork(mix){\\group(layer:background){" RECT(
                           "w") "\\frame(fa,x:1in,y:1in,width:1in,"
                                "height:1in){A}}\n" RECT("m") "\n"
                                                              "\\group(layer:notes){" RECT(
                                                                  "s") "\\frame(fb,x:1in,"
                                                                       "y:2in,"
                                                                       "width:1in,height:"
                                                                       "1in){B}}}\n"
                                                                       "\\paginate(t,"
                                                                       "decorations:[mix])"
                                                                       "{x}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "[mix/background] @@t/1/mix/fa [mix/text] @t/1 [mix/notes] @@t/1/mix/fb"));
    doc_close(&d);
    /* The same decoration rows on later pages bind to those pages' own body
     * and item frames. A blank side break interrupts the range. */
    CHECK(doc_open(&d, LAYERS "\\artwork(ident){\\frame(h,x:1in,y:1in,width:2in,height:1in){H}}\n"
                              "\\paginate(t,decorations:[ident]){Body}\n"));
    const unsigned counts[] = {5};
    const litryn_publishing_page_mark mark = {
        .sequence = 0, .occurrence = 3, .kind = LITRYN_PUBLISHING_PAGE_BLANK};
    const litryn_publishing_occurrences resolved = {
        .count = 1, .counts = counts, .marks = &mark, .mark_count = 1};
    d.counts = &resolved;
    CHECK(doc_build(&d) && d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(d.view.layer_count == 13 && d.view.layer_row_count == 7 && d.view.copy_count == 4 &&
          d.view.instance_count == 3 && d.view.generated_frame_count == 5);
    CHECK(drawn(&d, 0, "[ident] @@t/1/ident/h @t/1") &&
          drawn(&d, 1, "[ident] @@t/2/ident/h @t/2") && drawn(&d, 2, "@t/3") &&
          drawn(&d, 3, "[ident] @@t/4/ident/h @t/4") && drawn(&d, 4, "[ident] @@t/5/ident/h @t/5"));
    for (size_t j = 0; j < d.view.frame_count; ++j)
    {
        const litryn_publishing_frame_view frame = litryn_publishing_frame_at(d.view.order, j);
        CHECK(frame.paint == (frame.definition->generated ? (j == 2 ? 0u : 2u) : 1u));
    }
    doc_close(&d);
    /* A spread paints layer by layer: each page's content of a layer, then the spread's own
     * children of that layer. */
    CHECK(doc_open(&d, LAYERS
                   "\\spread{\n"
                   "\\page(l,width:4in,height:4in){\\group(layer:background){" RECT("a") "}\n" RECT(
                       "b") "\n"
                            "\\group(layer:notes){" RECT(
                                "c") "}}\n"
                                     "\\page(r,width:4in,height:4in)\n"
                                     "\\group(layer:background){" RECT("sa") "}\n" RECT(
                                         "sb") "\n"
                                               "\\group("
                                               "layer:"
                                               "notes){" RECT("sc") "}\n"
                                                                    "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "a [@spread1/background] b [@spread1/text] c [@spread1/notes]") &&
          drawn(&d, 1, "[@spread1/background] [@spread1/text] [@spread1/notes]"));
    doc_close(&d);
    /* Spread children of one layer only paint whole, after the page's content of it. */
    CHECK(doc_open(&d, LAYERS "\\spread{\n"
                              "\\page(l,width:4in,height:4in){\\group(layer:notes){" RECT(
                                  "c") "}}\n"
                                       "\\page(r,width:4in,height:4in)\n"
                                       "\\group(layer:background){" RECT("sa") "}\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "[@spread1] c"));
    doc_close(&d);
    /* A spread's own children follow the declared order too. */
    CHECK(outcome_is(
        LAYERS "\\spread{\n\\page(l,width:4in,height:4in)\n"
               "\\page(r,width:4in,height:4in)\n"
               "\\group(layer:notes){" RECT("c") "}\n"
                                                 "\\group(layer:background){" RECT("a") "}}\n",
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS));
    /* Out of order, nested, undeclared, or without a default. */
    CHECK(outcome_is(LAYERS PAGE
                     "{\\group(layer:notes){" RECT("c") "}\n"
                                                        "\\group(layer:background){" RECT("a") "}}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS));
    CHECK(outcome_is(LAYERS PAGE "{\\group{\\group(layer:notes){" RECT("c") "}}}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS));
    CHECK(outcome_is(LAYERS PAGE "{\\group(layer:margin){" RECT("c") "}}",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS));
    CHECK(outcome_is("\\document(layers:[a,b])\n" PAGE, LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_LAYERS));
    CHECK(outcome_is(PAGE "{\\group(layer:notes){" RECT("c") "}}", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_LAYERS));
    puts("PASS document layers: declared order, layer by layer, decorations and spread children "
         "in their own children's layers");
    return true;
}

/* Forty document layers, as many as a document declares: names found whatever their order, a
 * decoration's parts on layers far apart, a paginate's text between them, non-printing layers
 * flagged, and a name declared twice refused at its second place. */
static bool many_document_layers(void)
{
    char declared[512] = "\\document(layers:[";
    size_t used = strlen(declared);
    for (unsigned k = 0; k < 40; ++k)
    {
        used +=
            (size_t)snprintf(declared + used, sizeof(declared) - used, "%sL%u", k ? "," : "", k);
    }
    CHECK(used < sizeof(declared) - 64);
    static char text[4096];
    CHECK(snprintf(text, sizeof(text),
                   "%s],default-layer:L20,non-printing:[L39,L25])\n"
                   "\\artwork(mix){\\group(layer:L1){" RECT("w") "}\\group(layer:L25){" RECT("m") "}\\group(layer:L38){" RECT(
                       "s") "}}\n"
                            "\\paginate(t,layer:L30,decorations:[mix]){x}\n" PAGE
                            "{\\group(layer:L2){" RECT("a") "}\\group(layer:L17){" RECT(
                                "c") "}" RECT("b") "\\group(layer:L39){" RECT("d") "}}\n",
                   declared) < (int)sizeof(text));
    doc d;
    CHECK(doc_open(&d, text));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.document_layer_count == 40 &&
          !strcmp(d.view.document_layers[d.view.default_layer], "L20"));
    CHECK(drawn(&d, 0, "[mix/L1] [mix/L25] @t/1 [mix/L38]"));
    CHECK(drawn(&d, 1, "a c b d"));
    for (size_t k = 0; k < 40; ++k)
    {
        CHECK(d.view.non_printing_layers[k] == (k == 25 || k == 39));
    }
    /* The decoration's layers, lowest first, as the view lists them. */
    const litryn_publishing_placement *mix = NULL;
    for (size_t i = 0; i < d.view.placement_count; ++i)
    {
        mix = !strcmp(d.view.placements[i].artwork_id, "mix") ? d.view.placements + i : mix;
    }
    CHECK(mix && mix->layer_count == 3 && mix->first_layer + 3 <= d.view.placement_layer_count &&
          d.view.placement_layers[mix->first_layer] == 1 &&
          d.view.placement_layers[mix->first_layer + 1] == 25 &&
          d.view.placement_layers[mix->first_layer + 2] == 38);
    size_t flagged = 0;
    for (size_t page = 0; page < d.view.page_count; ++page)
    {
        for (size_t i = 0; i < litryn_publishing_page_at(d.view.order, page).layer_count; ++i)
        {
            const litryn_publishing_layer local = litryn_publishing_layer_at(&d.view, page, i);
            const litryn_publishing_layer *row = &local;
            const bool expected = row->kind == LITRYN_PUBLISHING_LAYER_INSTANCE ? row->part == 25
                                  : row->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC && page == 1
                                      ? d.view.nodes[d.view.graphics[row->object].node].layer == 39
                                      : row->non_printing;
            CHECK(row->non_printing == expected);
            flagged += row->non_printing;
        }
    }
    CHECK(flagged >= 2);
    doc_close(&d);
    /* L33 written again, then L7: the first written again is the problem. */
    char twice[600];
    CHECK(snprintf(twice, sizeof(twice), "%s,L33,L7],default-layer:L1)\n" PAGE "{}\n", declared) <
          (int)sizeof(twice));
    CHECK(doc_open(&d, twice));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
          d.report.hint == LITRYN_PUBLISHING_HINT_LAYERS &&
          d.report.origin.start == (size_t)(strstr(twice, ",L33,L7]") - twice) + 1 &&
          d.report.origin.length == 3);
    doc_close(&d);
    puts("PASS many document layers: forty declared, found by name, painted in order, flagged");
    return true;
}

/* With a binding pages have sides (LANGUAGE §7): page 1 on `first-page`, right by default;
 * `inside` and `outside` margins land on the spine and outer edges of each side; `left:` and
 * `right:` decorations choose by side, below `first`. Without a binding there are no sides. */
static bool binding_sides(void)
{
    doc d;
    const unsigned counts[] = {3};
    const litryn_publishing_occurrences resolved = {.counts = counts, .count = 1};
    CHECK(doc_open(&d,
                   "\\document(binding:left,margin:(inside:1in,outside:0.5in))\n"
                   "\\artwork(l){" RECT("gl") "}\n"
                                              "\\artwork(r){" RECT(
                                                  "gr") "}\n"
                                                        "\\artwork(f){" RECT(
                                                            "gf") "}\n"
                                                                  "\\paginate(t,decorations:(first:"
                                                                  "[f],left:[l],right:[r])){x}\n"));
    d.counts = &resolved;
    CHECK(doc_build(&d) && d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->side ==
              LITRYN_PUBLISHING_SIDE_RIGHT &&
          litryn_publishing_page_definition_at(d.view.order, 1)->side ==
              LITRYN_PUBLISHING_SIDE_LEFT &&
          litryn_publishing_page_definition_at(d.view.order, 2)->side ==
              LITRYN_PUBLISHING_SIDE_RIGHT);
    CHECK(drawn(&d, 0, "[f] @t/1") && drawn(&d, 1, "[l] @t/2") && drawn(&d, 2, "[r] @t/3"));
    /* A right page's inside is its left edge; a left page's, its right. */
    CHECK(litryn_publishing_frame_at(d.view.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_X]
                  .absolute.numerator == 1 &&
          litryn_publishing_frame_at(d.view.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_X]
                  .absolute.denominator == 1);
    CHECK(litryn_publishing_frame_at(d.view.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_X]
                  .absolute.numerator == 1 &&
          litryn_publishing_frame_at(d.view.order, 1)
                  .definition->lengths[LITRYN_PUBLISHING_X]
                  .absolute.denominator == 2);
    CHECK(litryn_publishing_frame_at(d.view.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                  .absolute.numerator == litryn_publishing_frame_at(d.view.order, 1)
                                             .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                                             .absolute.numerator &&
          litryn_publishing_frame_at(d.view.order, 0)
                  .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                  .absolute.numerator == 1719);
    doc_close(&d);
    /* first-page: left starts on a left page. */
    CHECK(doc_open(&d, "\\document(binding:left,first-page:left)\n\\paginate(t){x}\n"));
    CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->side ==
          LITRYN_PUBLISHING_SIDE_LEFT);
    doc_close(&d);
    /* Without a binding each page is read as a right page of a left-bound document, so a binding
     * moves the edges of the left pages alone. */
#define SIDED \
    "margin:(inside:1in,outside:0.5in),bleed:(inside:0in,outside:1in/8),slug:(outside:1in/4))"
    doc unbound;
    CHECK(doc_open(&unbound, "\\document(" SIDED "\n\\paginate(t){x}\n"));
    CHECK(doc_open(&d, "\\document(binding:left," SIDED "\n\\paginate(t){x}\n"));
#undef SIDED
    d.counts = unbound.counts = &resolved;
    CHECK(doc_build(&d) && d.report.outcome == LITRYN_PUBLISHING_READY && doc_build(&unbound) &&
          unbound.report.outcome == LITRYN_PUBLISHING_READY && unbound.view.page_count == 3);
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_publishing_page *page = litryn_publishing_page_definition_at(
                                         unbound.view.order, i),
                                     *bound = litryn_publishing_page_definition_at(d.view.order, i);
        const litryn_quantity_length *edges[] = {page->paper->margins, page->paper->bleed,
                                                 page->paper->slug};
        const litryn_quantity_length *turned[] = {bound->paper->margins, bound->paper->bleed,
                                                  bound->paper->slug};
        CHECK(page->side == LITRYN_PUBLISHING_SIDE_NONE);
        for (size_t k = 0; k < 3; ++k)
        {
            for (size_t e = 0; e < 4; ++e)
            {
                const size_t at = i == 1 && e % 2 ? 4 - e : e; /* A left page's: mirrored. */
                CHECK(same_length(&edges[k][e], &turned[k][at]));
            }
            CHECK(edges[k][1].absolute.denominator == (k == 0 ? 2U : k == 1 ? 8U : 4U));
        }
    }
    doc_close(&d);
    doc_close(&unbound);
    /* Decorations by side need a binding; a record names left and right or inside and outside. */
    CHECK(outcome_is("\\artwork(l){" RECT("gl") "}\n\\paginate(t,decorations:(left:[l])){x}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_DECORATION_KEY));
    CHECK(outcome_is("\\document(binding:left)\n\\paginate(t,margin:(inside:1in,left:1in)){x}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_INSETS));
    CHECK(outcome_is("\\document(binding:upward)\n", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_VALUE_KIND));
    puts("PASS binding: sides from page order, inside and outside margins, decorations by side");
    return true;
}

/* What breaks make of pages (LANGUAGE §4 rules 3 and 7, §7): an occurrence composition found a
 * `break-before` page break to open takes `first:` decorations; a blank one a side break inserted
 * carries nothing; a root spread starts on a left page, after one blank page when it would not,
 * which is never written on. Side breaks need a binding. */
static bool break_pages(void)
{
    doc d;
    const unsigned counts[] = {4};
    const litryn_publishing_page_mark marks[] = {
        {.sequence = 0, .occurrence = 2, .kind = LITRYN_PUBLISHING_PAGE_BLANK},
        {.sequence = 0, .occurrence = 3, .kind = LITRYN_PUBLISHING_PAGE_OPENED}};
    const litryn_publishing_occurrences resolved = {
        .counts = counts, .count = 1, .marks = marks, .mark_count = 2};
    CHECK(doc_open(
        &d, "\\document(binding:left)\n"
            "\\artwork(f){" RECT("gf") "}\n"
                                       "\\artwork(r){" RECT(
                                           "gr") "}\n"
                                                 "\\paginate(t,columns:2,column-rule:(paint:black),"
                                                 "decorations:(first:[f],rest:[r])){x}\n"));
    d.counts = &resolved;
    CHECK(doc_build(&d) && d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 4);
    CHECK(litryn_publishing_page_definition_at(d.view.order, 1)->opening ==
              LITRYN_PUBLISHING_PAGE_BLANK &&
          litryn_publishing_page_definition_at(d.view.order, 2)->opening ==
              LITRYN_PUBLISHING_PAGE_OPENED &&
          !litryn_publishing_page_definition_at(d.view.order, 3)->opening);
    CHECK(drawn(&d, 0, "[f] @t/1") && drawn(&d, 1, "@t/2") && drawn(&d, 2, "[f] @t/3") &&
          drawn(&d, 3, "[r] @t/4"));
    /* The blank page rules no columns. */
    CHECK(litryn_publishing_frame_at(d.view.order, 1).rule_box == 0 &&
          litryn_publishing_frame_at(d.view.order, 0).rule_box != 0);
    /* Marks out of order are no graph. */
    const litryn_publishing_page_mark unordered[] = {marks[1], marks[0]};
    const litryn_publishing_occurrences wrong = {
        .counts = counts, .count = 1, .marks = unordered, .mark_count = 2};
    litryn_publishing_report unbuilt = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), d.source, ID, d.authored,
                                            &wrong, NULL,
                                            &unbuilt) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_report_destroy(&unbuilt);
    doc_close(&d);
    /* A root spread after a left page starts on the next left page: one blank page, `@blank1`,
     * on its first page's paper, with nothing on it and a warning at the spread. */
    CHECK(doc_open(&d, "\\document(binding:left)\n"
                       "\\page(a,width:4in,height:5in)\n"
                       "\\page(b,width:4in,height:5in)\n"
                       "\\spread{\n\\page(l,width:3in,height:5in){" RECT(
                           "gl") "}\n"
                                 "\\page(r,width:3in,height:5in)\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 5);
    CHECK(!strcmp(litryn_publishing_page_at(d.view.order, 2).id, "@blank1") &&
          litryn_publishing_page_definition_at(d.view.order, 2)->opening ==
              LITRYN_PUBLISHING_PAGE_BLANK &&
          litryn_publishing_page_definition_at(d.view.order, 2)->side ==
              LITRYN_PUBLISHING_SIDE_RIGHT &&
          litryn_publishing_page_definition_at(d.view.order, 2)->paper->width.absolute.numerator ==
              3 &&
          litryn_publishing_page_definition_at(d.view.order, 3)->side ==
              LITRYN_PUBLISHING_SIDE_LEFT &&
          !strcmp(litryn_publishing_page_at(d.view.order, 3).id, "l"));
    CHECK(drawn(&d, 2, "") && drawn(&d, 3, "gl"));
    /* A blank page the sides rule inserts is the document's own rule: it warns of nothing. */
    CHECK(d.view.warning_count == 0);
    doc_close(&d);
    /* A spread that already starts on a left page, and one with no binding, need none. */
    CHECK(doc_open(
        &d, "\\document(binding:left)\n\\page(a,width:4in,height:5in)\n"
            "\\spread{\n\\page(l,width:3in,height:5in)\n\\page(r,width:3in,height:5in)\n}\n"));
    CHECK(d.view.page_count == 3 &&
          !litryn_publishing_page_definition_at(d.view.order, 1)->opening &&
          d.view.warning_count == 0);
    doc_close(&d);
    CHECK(doc_open(
        &d, "\\spread{\n\\page(l,width:3in,height:5in)\n\\page(r,width:3in,height:5in)\n}\n"));
    CHECK(d.view.page_count == 2 &&
          !litryn_publishing_page_definition_at(d.view.order, 0)->opening);
    doc_close(&d);
    /* `area:` where the side decides the box (LANGUAGE §7): a decoration takes a row for the
     * right pages and one for the left; a designed left page's leaf its own side's; a group,
     * with one transform, refuses. */
    CHECK(doc_open(&d, "\\document(binding:left,margin:(top:1in,bottom:1in,inside:1in,"
                       "outside:1in/2))\n"
                       "\\artwork(m){\\rectangle(area:margins,fill:(r:1,g:2,b:3))}\n"
                       "\\paginate(t,width:6in,height:8in,decorations:[m]){x}\n"
                       "\\page(a,width:6in,height:8in){\\rectangle(area:margins,"
                       "fill:(r:1,g:2,b:3))\\frame(f,area:margins){y}}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.placement_override_count == 2);
    CHECK(d.view.placement_overrides[0].side == LITRYN_PUBLISHING_SIDE_RIGHT &&
          d.view.placement_overrides[0].lengths[0].absolute.numerator == 1 &&
          d.view.placement_overrides[0].lengths[0].absolute.denominator == 1);
    CHECK(d.view.placement_overrides[1].side == LITRYN_PUBLISHING_SIDE_LEFT &&
          d.view.placement_overrides[1].lengths[0].absolute.numerator == 1 &&
          d.view.placement_overrides[1].lengths[0].absolute.denominator == 2 &&
          d.view.placement_overrides[1].lengths[2].absolute.numerator == 9 &&
          d.view.placement_overrides[1].lengths[2].absolute.denominator == 2);
    /* The designed page is page 2, a left page: its outside is its left edge. */
    size_t on_page = SIZE_MAX;
    for (size_t i = 0; i < d.view.graphic_count; ++i)
    {
        on_page = d.view.graphics[i].page == 1 ? i : on_page;
    }
    CHECK(on_page != SIZE_MAX &&
          litryn_publishing_page_definition_at(d.view.order, 1)->side ==
              LITRYN_PUBLISHING_SIDE_LEFT &&
          d.view.graphics[on_page].lengths[0].absolute.numerator == 1 &&
          d.view.graphics[on_page].lengths[0].absolute.denominator == 2);
    /* So does its text frame, whose story is set in that box. */
    size_t framed = SIZE_MAX;
    for (size_t i = 0; i < d.view.frame_count; ++i)
    {
        framed = !strcmp(litryn_publishing_frame_at(d.view.order, i).id, "f") ? i : framed;
    }
    CHECK(framed != SIZE_MAX && litryn_publishing_frame_at(d.view.order, framed).page == 1 &&
          litryn_publishing_frame_at(d.view.order, framed)
                  .definition->lengths[0]
                  .absolute.numerator == 1 &&
          litryn_publishing_frame_at(d.view.order, framed)
                  .definition->lengths[0]
                  .absolute.denominator == 2 &&
          litryn_publishing_frame_at(d.view.order, framed)
                  .definition->lengths[2]
                  .absolute.numerator == 9 &&
          litryn_publishing_frame_at(d.view.order, framed)
                  .definition->lengths[2]
                  .absolute.denominator == 2);
    doc_close(&d);
    CHECK(outcome_is("\\document(binding:left,margin:(inside:1in,outside:1in/2))\n"
                     "\\page(a,width:6in,height:8in){\\group(area:margins){" RECT("g") "}}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    CHECK(outcome_is(
        "\\document(binding:left,margin:(inside:1in,outside:1in/2))\n"
        "\\artwork(m){\\group(area:margins){" RECT("g") "}}\n"
                                                        "\\paginate(t,decorations:[m]){x}\n",
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_AREA));
    /* `left` and `right` breaks need a binding. */
    CHECK(outcome_is("\\style(h,break-before:right)\n\\paginate(t){x}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SIDE_BREAK));
    CHECK(outcome_is("\\document(binding:left)\n\\style(h,break-before:left)\n\\paginate(t){x}\n",
                     LITRYN_PUBLISHING_READY, LITRYN_PUBLISHING_HINT_NONE));
    puts("PASS break pages: opened pages take first:, blank pages carry nothing, spreads start "
         "left");
    return true;
}

/* A spread (LANGUAGE §7): two or more pages in a row, a column or free; each is a page of its
 * own, and the spread's other children paint over every page, in spread coordinates. They are the
 * spread's: no Layers action takes them from a page. */
/* Colour values (LANGUAGE §5): `\let` colours, built-ins, grey and tints, read by graphics;
 * a colour where a number belongs, an unknown name and a part out of range are located. */
/* A drawn shape given neither a fill nor a stroke draws the default line, 1pt black, as its
 * outline, as a line draws its stroke; a fill that paints drops it, in place or from a style; a
 * stroke's parts without a paint merge with it; `stroke: none` draws nothing, and only a fill and
 * a stroke both written none are warned of (LANGUAGE §5). */
static bool shape_outlines(void)
{
    static const char *const shapes[] = {
        "\\line(x:0in,y:0in,to:(x:1in,y:0in))",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in)",
        "\\ellipse(x:0in,y:0in,width:1in,height:1in)",
        "\\path(x:0in,y:0in){\\move(x:0in,y:0in) \\to(x:1in,y:1in)}",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:none)",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:(width:2pt))",
        "\\ellipse(x:0in,y:0in,width:1in,height:1in,fill:(r:255,g:0,b:0))",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,style:solid)",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:\\linear-gradient([black,white]))",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:255,g:0,b:0),stroke:(width:2pt))",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:none)",
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:none,stroke:none)",
    };

    enum
    {
        SHAPES = sizeof(shapes) / sizeof(shapes[0])
    };

    /* 1: stroked black, 2: filled, 3: both, 0: nothing; and its stroke's width in points. */
    static const unsigned char paints[SHAPES] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 3, 0, 0};
    static const unsigned char points[SHAPES] = {1, 1, 1, 1, 1, 2, 1, 1, 1, 2, 1, 1};
    char text[4096] = "\\style(solid,fill:(r:255,g:0,b:0))\n\\page(p,width:4in,height:4in){\n";
    for (size_t i = 0; i < SHAPES; ++i)
    {
        strcat(text, shapes[i]);
        strcat(text, "\n");
    }
    strcat(text, "}\n");
    doc d;
    CHECK(doc_open(&d, text));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == SHAPES);
    const litryn_publishing_graphic *g = d.view.graphics;
    for (size_t i = 0; i < SHAPES; ++i)
    {
        const bool line = i == 0;
        /* A gradient fill is its parts' (below), whatever its bit. */
        const unsigned want = ((paints[i] & 1u) ? LITRYN_PUBLISHING_STROKED : 0u) |
                              ((paints[i] & 2u) ? LITRYN_PUBLISHING_FILLED : 0u);
        CHECK(line || (i == 8 ? !(g[i].paints & LITRYN_PUBLISHING_STROKED) : g[i].paints == want));
        if (paints[i] & 1u)
        {
            /* Black, as a line's own stroke is, at its width. */
            const litryn_ink *ink = line ? &g[i].ink : &g[i].stroke_ink;
            CHECK(!memcmp(ink, &g[0].ink, sizeof(*ink)) &&
                  !(line ? g[i].rgb : g[i].stroke_rgb)[0] &&
                  !(line ? g[i].rgb : g[i].stroke_rgb)[1] &&
                  !(line ? g[i].rgb : g[i].stroke_rgb)[2] &&
                  g[i].lengths[4].absolute.numerator * LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR ==
                      points[i] * g[i].lengths[4].absolute.denominator);
        }
    }
    CHECK(GRAPHIC_PARTS(d.view, &g[8]).gradients->fill.count == 2);
    /* The one warning: the shape whose fill and stroke are both none. */
    size_t warned = 0;
    for (size_t k = 0; k < d.view.warning_count; ++k)
    {
        if (d.view.warnings[k].kind == LITRYN_PUBLISHING_WARNING_SHAPE_PAINT)
        {
            CHECK(d.view.warnings[k].origin.start == g[SHAPES - 1].whole.start);
            ++warned;
        }
    }
    CHECK(warned == 1);
    doc_close(&d);
    return true;
}

static bool color_values(void)
{
    doc d;
    CHECK(doc_open(&d,
                   "\\let(rust:(r:180,g:80,b:40),pale:\\tint(rust,amount:40%),ink:black,"
                   "side:1in)\n"
                   "\\page(p,width:4in,height:4in){\n"
                   "\\rectangle(x:0in,y:0in,width:side,height:1in,fill:rust)\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:pale)\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                   "fill:(gray:40%))\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:ink)\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                   "fill:\\tint(paper,amount:100%))\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:10,g:10,b:200))\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:#0a0ac8)\n"
                   "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:\\tint(#0A0AC8,amount:40%))\n"
                   "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 8);
    static const unsigned expected[8][3] = {{180, 80, 40}, {225, 185, 169}, {153, 153, 153},
                                            {0, 0, 0},     {255, 255, 255}, {10, 10, 200},
                                            {10, 10, 200}, {157, 157, 233}};
    for (size_t i = 0; i < 8; ++i)
    {
        CHECK(!memcmp(d.view.graphics[i].rgb, expected[i], sizeof(expected[i])));
    }
    /* An RGB colour written out, either way, is one; a name, a tint and another colour are not. */
    for (size_t i = 0; i < 8; ++i)
    {
        CHECK(d.view.graphics[i].rgb_written == (i == 5 || i == 6));
    }
    CHECK(d.view.value_count == 4 && d.view.values[0].kind == LITRYN_PUBLISHING_VALUE_COLOR &&
          d.view.values[0].rgb == 0xb45028u &&
          d.view.values[3].kind != LITRYN_PUBLISHING_VALUE_COLOR);
    doc_close(&d);

    static const struct
    {
        const char *source;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
    } refused[] = {
        {"\\page(p,width:4in,height:4in){\\rectangle(x:0in,y:0in,width:1in,"
         "height:1in,fill:(r:300,g:0,b:0))}\n",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR},
        {"\\page(p,width:4in,height:4in){\\rectangle(x:0in,y:0in,width:1in,"
         "height:1in,fill:rust)}\n",
         LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
        {"\\let(rust:(r:1,g:2,b:3))\n\\page(p,width:rust,height:4in)\n",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR_NUMBER},
        {"\\let(pale:\\tint((r:1,g:2,b:3),amount:140%))\n", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(grey:(gray:2))\n", LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(outcome_is(refused[i].source, refused[i].outcome, refused[i].hint));
    }
    /* Gradients (LANGUAGE §5): named, or written in place; they fill rectangles and shapes. */
    CHECK(doc_open(&d, "\\let(sea:\\linear-gradient([black,(r:255,g:255,b:255)],angle:90deg))\n"
                       "\\page(p,width:4in,height:4in){\n"
                       "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:sea)\n"
                       "\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                       "fill:\\radial-gradient([(at:20%,paint:black),(at:100%,paint:white)]))\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 2);
    const litryn_gradient *sea = &GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->fill;
    CHECK(sea->count == 2 && !sea->radial && sea->angle.numerator == 90 &&
          STOP(d.view, sea, 1).rgb == 0xffffffu &&
          STOP(d.view, sea, 1).at.numerator == STOP(d.view, sea, 1).at.denominator);
    const litryn_gradient *round = &GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->fill;
    CHECK(round->radial && round->count == 2 &&
          STOP(d.view, round, 0).at.numerator * 5 == STOP(d.view, round, 0).at.denominator);
    CHECK(d.view.values[0].gradient.count == 2);
    doc_close(&d);
    /* A whole stroke takes one too: a line's, as its paint, and a shape's (LANGUAGE §5). */
    CHECK(doc_open(&d, "\\let(sea:\\linear-gradient([black,white]))\n"
                       "\\page(p,width:4in,height:4in){\n"
                       "\\line(x:0in,y:0in,to:(x:1in,y:1in),stroke:(paint:sea,width:2pt))\n"
                       "\\ellipse(x:0in,y:0in,width:1in,height:1in,stroke:sea)\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 2 &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->fill.count == 2 &&
          !GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->stroke.count &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->stroke.count == 2 &&
          !GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->fill.count &&
          d.view.graphics[1].paints == LITRYN_PUBLISHING_STROKED);
    doc_close(&d);
    /* Any number of stops from two (LANGUAGE §5): twelve, each read, and a shape naming the list
     * and one writing it again share one list. */
#define BAND \
    "(r:255,g:0,b:0),(r:235,g:20,b:10),(r:215,g:40,b:20),(r:195,g:60,b:30),(r:175,g:80,b:40)," \
    "(r:155,g:100,b:50),(r:135,g:120,b:60),(r:115,g:140,b:70),(r:95,g:160,b:80)," \
    "(r:75,g:180,b:90),(r:55,g:200,b:100),(r:35,g:220,b:110)"
    CHECK(doc_open(&d, "\\let(band:\\linear-gradient([" BAND "]))\n"
                       "\\page(p,width:4in,height:4in){\\rectangle(x:0in,y:0in,width:1in,"
                       "height:1in,fill:band)\\ellipse(x:1in,y:0in,width:1in,height:1in,"
                       "fill:\\linear-gradient([" BAND "]))}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 2);
    {
        const litryn_gradient *named = &GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->fill;
        const litryn_gradient *written =
            &GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->fill;
        CHECK(named->count == 12 && written->count == 12 && named->stops == written->stops &&
              STOP(d.view, named, 0).rgb == 0xff0000u && STOP(d.view, named, 11).rgb == 0x23dc6eu &&
              STOP(d.view, named, 11).at.numerator == 11 &&
              STOP(d.view, named, 11).at.denominator == 11 &&
              STOP(d.view, named, 6).at.numerator == 6);
    }
    doc_close(&d);
#undef BAND
    /* A box's corner and edge records may be named with \\let, read as if written in place. */
    CHECK(doc_open(&d, "\\let(tab:(top-left:2pt,bottom-right:3pt),rules:(top:black,"
                       "bottom:(paint:white,width:2pt)))\n"
                       "\\page(p,width:4in,height:4in){\n"
                       "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black,corner:tab)\n"
                       "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:rules)\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 2);
    const litryn_publishing_corner *tab =
        &GRAPHIC_PARTS(d.view, &d.view.graphics[0]).corner->corner;
    CHECK(tab->form == 2 &&
          tab->radius[0].absolute.numerator * 72 == 2 * tab->radius[0].absolute.denominator &&
          !tab->radius[1].absolute.numerator && !tab->radius[3].absolute.numerator &&
          tab->radius[2].absolute.numerator * 24 == tab->radius[2].absolute.denominator);
    const litryn_publishing_graphic *ruled = &d.view.graphics[1];
    CHECK(ruled->edges && GRAPHIC_PARTS(d.view, ruled).line->named &&
          ruled->edges <= d.view.box_edge_count &&
          d.view.box_edges[ruled->edges - 1].written == 5u &&
          d.view.box_edges[ruled->edges - 1].edge[2].line.rgb == 0xffffffu);
    doc_close(&d);
    /* A named record that is no corner, and one with an edge beside a line's part, are located. */
    CHECK(outcome_is("\\let(tab:(top-middle:2pt))\n\\page(p,width:4in,height:4in){"
                     "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black,corner:tab)}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_CORNER));
    CHECK(outcome_is("\\let(rules:(top:black,width:2pt))\n\\page(p,width:4in,height:4in){"
                     "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:rules)}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_EDGE));
    /* A box's edge and a named line take a gradient as any line does (LANGUAGE §5), the named
     * line's paint kept with it and an edge's in its line. */
    CHECK(doc_open(&d,
                   "\\let(fine-rule:(paint:\\linear-gradient([black,white]),width:1pt))\n"
                   "\\page(p,width:4in,height:4in){\\rectangle(x:0in,y:0in,width:1in,"
                   "height:1in,stroke:(top:\\linear-gradient([white,black]),left:fine-rule))}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.value_count == 1 &&
          d.view.values[0].kind == LITRYN_PUBLISHING_VALUE_LINE &&
          d.view.values[0].line.gradient.count == 2 &&
          STOP(d.view, &d.view.values[0].line.gradient, 0).rgb == 0 && d.view.graphic_count == 1);
    const litryn_publishing_graphic *edged = &d.view.graphics[0];
    CHECK(edged->edges && edged->edges <= d.view.box_edge_count);
    const litryn_publishing_stroke_edges *row = &d.view.box_edges[edged->edges - 1];
    CHECK(row->written == 9u && row->edge[0].line.gradient.count == 2 &&
          STOP(d.view, &row->edge[0].line.gradient, 0).rgb == 0xffffffu &&
          row->edge[0].line.rgb == 0xffffffu && row->edge[3].line.gradient.count == 2 &&
          STOP(d.view, &row->edge[3].line.gradient, 1).rgb == 0xffffffu);
    doc_close(&d);
    static const char *const unshaded[] = {
        /* One stop, a mixed list, a position going back, an angle past a turn. */
        "\\let(g:\\linear-gradient([black]))\n",
        "\\let(g:\\linear-gradient([black,(at:50%,paint:white)]))\n",
        "\\let(g:\\linear-gradient([(at:60%,paint:black),(at:50%,paint:white)]))\n",
        "\\let(g:\\linear-gradient([black,white],angle:400deg))\n",
        "\\let(g:\\radial-gradient([black,white],angle:30deg))\n",
    };
    for (size_t i = 0; i < sizeof(unshaded) / sizeof(*unshaded); ++i)
    {
        CHECK(outcome_is(unshaded[i], LITRYN_PUBLISHING_UNSUPPORTED,
                         LITRYN_PUBLISHING_HINT_GRADIENT));
    }
    CHECK(outcome_is("\\let(g:\\linear-gradient([black,white]))\n\\page(p,width:g,height:4in)\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR_NUMBER));
    puts("PASS colour values: named, built-in, grey, tints and gradients; misuse located");
    return true;
}

/* A document lists its spot inks where it reads each first, whatever holds the record; an ink has
 * one digest in every document and two different inks two; a record that gives a listed ink's name
 * another fallback makes the list disputed, the first record's standing. */
#define SPOT(name, cyan) "(spot:\"" name "\",fallback:(c:" cyan ",m:0%,y:0%,k:0%))"
#define SPOT_A SPOT("A", "1%")
#define SPOT_B SPOT("B", "2%")
#define SPOT_C SPOT("C", "3%")
#define SPOT_D SPOT("D", "4%")
#define SPOT_E "(fallback:(c:5%,m:0%,y:0%,k:0%),spot:\"E\")"
#define OTHER_A SPOT("A", "2%")
#define MEETING_A SPOT("4ue2nhz6xasnf", "9%")
#define MEETING_B SPOT("wcnaiwp6ls4bh", "9%")
#define COLOURED(words) "\\paginate(t,width:4in,height:4in,margin:1in){" words "}\n"

static bool spot_inks_listed(void)
{
    static const char listed[] =
        "\\page(p,width:4in,height:4in){"
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:" SPOT_D ")}\n"
        "\\let(b:" SPOT_B ",a:" SPOT_A
        ")\n" COLOURED("\\color(" SPOT_C "){x} \\color(" SPOT_A "){y}") "\\let(e:" SPOT_E ")\n";
    doc d;
    CHECK(doc_open(&d, listed));
    static const char *const order[] = {"D", "B", "A", "C", "E"};
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.spot_count == 5 &&
          !d.view.spots_disputed);
    for (size_t i = 0; i < 5; ++i)
    {
        const litryn_spot_ink *spot = &d.view.spots[i];
        CHECK(!strcmp(spot->name, order[i]) && spot->digest &&
              spot->digest == litryn_spot_digest(spot) &&
              litryn_spot_find(d.view.spots, 5, spot->digest) == i);
    }
    const litryn_u64 a = d.view.spots[2].digest;
    CHECK(litryn_spot_find(d.view.spots, 2, a) == SIZE_MAX &&
          litryn_spot_find(NULL, 0, a) == SIZE_MAX);
    doc_close(&d);
    CHECK(doc_open(&d, "\\let(z:" SPOT("Z", "1%") ",a:" SPOT_A ")\n"));
    CHECK(d.view.spot_count == 2 && d.view.spots[0].digest != a && d.view.spots[1].digest == a);
    doc_close(&d);
    CHECK(doc_open(&d, "\\let(a:" OTHER_A ")\n"));
    CHECK(d.view.spot_count == 1 && d.view.spots[0].digest != a);
    doc_close(&d);
    CHECK(doc_open(&d, COLOURED("\\color(" SPOT_A "){x} \\color(" OTHER_A "){y}")));
    CHECK(d.view.spot_count == 1 && d.view.spots[0].digest == a && d.view.spots_disputed);
    doc_close(&d);
    /* Two names one digest names are two inks: the first read is the document's, and the other is
     * refused where a colour is read in it, never painted as the first. */
    CHECK(doc_open(&d, COLOURED("\\color(" MEETING_A "){x} \\color(" MEETING_B "){y}")));
    CHECK(d.view.spot_count == 1 && !strcmp(d.view.spots[0].name, "4ue2nhz6xasnf") &&
          d.view.spots_disputed);
    litryn_spot_ink other = d.view.spots[0];
    strcpy(other.name, "wcnaiwp6ls4bh");
    CHECK(litryn_spot_digest(&other) == d.view.spots[0].digest &&
          !litryn_spot_ink_equal(&other, &d.view.spots[0]));
    doc_close(&d);
    CHECK(outcome_is("\\let(a:" MEETING_A ",b:" MEETING_B ")\n", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_COLOR));
    puts("PASS spot inks: listed in reading order, named by their content, a second fallback of a "
         "name and a second ink of a digest disputed");
    return true;
}

#undef COLOURED
#undef MEETING_B
#undef MEETING_A
#undef OTHER_A
#undef SPOT_E
#undef SPOT_D
#undef SPOT_C
#undef SPOT_B
#undef SPOT_A
#undef SPOT

/* Print colour (LANGUAGE §5): CMYK, grey, Lab and spot records, the built-ins as inks, tints in
 * each space (a tint of a spot stays that ink), the document's spot inks, gradients in one space,
 * `overprint:` and the CMYK profile; misuse is located. Previews are the documented conversion. */
static bool ink_is(const litryn_ink *ink, unsigned space, unsigned flags, litryn_u64 spot,
                   unsigned v0, unsigned v1, unsigned v2, unsigned v3)
{
    if (ink->space != space || ink->flags != flags || ink->spot != spot || ink->value[0] != v0 ||
        ink->value[1] != v1 || ink->value[2] != v2 || ink->value[3] != v3)
    {
        fprintf(stderr, "ink %u %u %llx: %u %u %u %u\n", ink->space, ink->flags,
                (unsigned long long)ink->spot, ink->value[0], ink->value[1], ink->value[2],
                ink->value[3]);
        return false;
    }
    return true;
}

#define BOX "\\rectangle(x:0in,y:0in,width:1in,height:1in,"

static bool print_colours(void)
{
    doc d;
    CHECK(doc_open(
        &d,
        "\\let(sea:(c:80%,m:10%,y:0%,k:20%),fine:(c:12.34%,m:0%,y:0%,k:0%),"
        "clay:(l:60,a:30,b:-40),brand:(spot:\"Harbour Blue\",fallback:(c:100%,m:45%,y:0%,"
        "k:10%)),pale:\\tint(brand,amount:40%),half:\\tint(sea,amount:50%),"
        "light:\\tint(clay,amount:50%),grey:(gray:40%),blk:black,dark:\\tint(black,amount:"
        "100%))\n"
        "\\page(p,width:4in,height:4in){\n" BOX "fill:sea,stroke:(paint:brand,width:1pt),"
        "overprint:both)\n" BOX "fill:(fallback:(c:100%,m:45%,y:0%,k:10%),spot:\"Harbour "
        "Blue\"))\n" BOX "fill:registration)\n"
        "\\line(x:0in,y:0in,to:(x:1in,y:0in))\n"
        "\\line(x:0in,y:0in,to:(x:1in,y:0in),stroke:(paint:sea,width:2pt),overprint:stroke)\n" BOX
        "fill:\\linear-gradient([sea,white]))\n" BOX
        "fill:\\linear-gradient([(r:10,g:20,b:30),(gray:50%),black,\\tint(black,amount:50%)"
        "]))\n" BOX "fill:\\linear-gradient([brand,pale,paper]))\n" BOX
        "fill:\\linear-gradient([clay,black]))\n" BOX
        "fill:\\linear-gradient([grey,(gray:10%)]))\n" BOX "fill:\\linear-gradient([grey,sea]))\n"
        "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 11);
    /* One spot ink, named once though written twice. */
    CHECK(d.view.spot_count == 1 && !strcmp(d.view.spots[0].name, "Harbour Blue") &&
          d.view.spots[0].fallback[0] == 10000 && d.view.spots[0].fallback[1] == 4500 &&
          !d.view.spots[0].fallback[2] && d.view.spots[0].fallback[3] == 1000 &&
          !d.view.spots_disputed);
    const litryn_u64 brand = d.view.spots[0].digest;
    const litryn_publishing_value *v = d.view.values;
    CHECK(d.view.value_count == 10);
    CHECK(ink_is(&v[0].ink, LITRYN_INK_CMYK, 0, 0, 8000, 1000, 0, 2000) && v[0].rgb == 0x29b8ccu);
    /* An authored share is a whole number of hundredths of a percent. */
    CHECK(ink_is(&v[1].ink, LITRYN_INK_CMYK, 0, 0, 1234, 0, 0, 0));
    CHECK(ink_is(&v[2].ink, LITRYN_INK_LAB, 0, 0, 6000, 15800, 8800, 0) && v[2].rgb == 0xa97fd8u);
    CHECK(ink_is(&v[3].ink, LITRYN_INK_SPOT, 0, brand, 10000, 0, 0, 0) &&
          !strcmp(v[3].spot_name, "Harbour Blue"));
    /* A tint of a spot stays that ink; of CMYK, each channel; of Lab, towards white. */
    CHECK(ink_is(&v[4].ink, LITRYN_INK_SPOT, 0, brand, 4000, 0, 0, 0) && v[4].rgb == 0x93c9f5u);
    CHECK(ink_is(&v[5].ink, LITRYN_INK_CMYK, 0, 0, 4000, 500, 0, 1000) && v[5].rgb == 0x8adae6u);
    CHECK(ink_is(&v[6].ink, LITRYN_INK_LAB, 0, 0, 8000, 14300, 10800, 0));
    CHECK(ink_is(&v[7].ink, LITRYN_INK_GRAY, 0, 0, 4000, 0, 0, 0) && v[7].rgb == 0x999999u);
    /* The built-in black by name keeps its flag; a tint of it, even a whole one, does not. */
    CHECK(ink_is(&v[8].ink, LITRYN_INK_CMYK, LITRYN_INK_BLACK, 0, 0, 0, 0, 10000) && !v[8].rgb);
    CHECK(ink_is(&v[9].ink, LITRYN_INK_CMYK, 0, 0, 0, 0, 0, 10000));
    char text[64];
    CHECK(value_text(d.view.stops, &v[0], text, sizeof(text)) &&
          !strcmp(text, "(c: 80%, m: 10%, y: 0%, k: 20%) #29b8cc"));
    CHECK(value_text(d.view.stops, &v[1], text, sizeof(text)) &&
          !strcmp(text, "(c: 12.34%, m: 0%, y: 0%, k: 0%) #e0ffff"));
    CHECK(value_text(d.view.stops, &v[2], text, sizeof(text)) &&
          !strcmp(text, "(l: 60, a: 30, b: -40) #a97fd8"));
    CHECK(value_text(d.view.stops, &v[4], text, sizeof(text)) &&
          !strcmp(text, "(spot: \"Harbour Blue\") 40% #93c9f5"));
    const litryn_publishing_graphic *g = d.view.graphics;
    CHECK(ink_is(&g[0].ink, LITRYN_INK_CMYK, 0, 0, 8000, 1000, 0, 2000) &&
          ink_is(&g[0].stroke_ink, LITRYN_INK_SPOT, 0, brand, 10000, 0, 0, 0) &&
          g[0].overprint == (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED));
    CHECK(ink_is(&g[1].ink, LITRYN_INK_SPOT, 0, brand, 10000, 0, 0, 0) && !g[1].overprint);
    CHECK(ink_is(&g[2].ink, LITRYN_INK_REGISTRATION, 0, 0, 10000, 0, 0, 0) && !g[2].rgb[0]);
    /* A line's stroke is the built-in black unless written. */
    CHECK(ink_is(&g[3].ink, LITRYN_INK_CMYK, LITRYN_INK_BLACK, 0, 0, 0, 0, 10000));
    CHECK(g[4].overprint == LITRYN_PUBLISHING_STROKED && g[4].ink.space == LITRYN_INK_CMYK);
    /* Gradients: one space each, the built-ins taking the others'. */
    const litryn_gradient *cmyk = &GRAPHIC_PARTS(d.view, &g[5]).gradients->fill;
    CHECK(ink_is(&STOP(d.view, cmyk, 0).ink, LITRYN_INK_CMYK, 0, 0, 8000, 1000, 0, 2000) &&
          ink_is(&STOP(d.view, cmyk, 1).ink, LITRYN_INK_CMYK, 0, 0, 0, 0, 0, 0));
    const litryn_gradient *rgb = &GRAPHIC_PARTS(d.view, &g[6]).gradients->fill;
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(ink_is(&STOP(d.view, rgb, k).ink, LITRYN_INK_RGB, 0, 0, 0, 0, 0, 0));
    }
    CHECK(STOP(d.view, rgb, 1).rgb == 0x808080u && !STOP(d.view, rgb, 2).rgb &&
          STOP(d.view, rgb, 3).rgb == 0x808080u);
    const litryn_gradient *spot = &GRAPHIC_PARTS(d.view, &g[7]).gradients->fill;
    CHECK(ink_is(&STOP(d.view, spot, 0).ink, LITRYN_INK_SPOT, 0, brand, 10000, 0, 0, 0) &&
          ink_is(&STOP(d.view, spot, 1).ink, LITRYN_INK_SPOT, 0, brand, 4000, 0, 0, 0) &&
          ink_is(&STOP(d.view, spot, 2).ink, LITRYN_INK_SPOT, 0, brand, 0, 0, 0, 0));
    CHECK(ink_is(&STOP(d.view, &GRAPHIC_PARTS(d.view, &g[8]).gradients->fill, 1).ink,
                 LITRYN_INK_LAB, 0, 0, 0, 12800, 12800, 0));
    CHECK(ink_is(&STOP(d.view, &GRAPHIC_PARTS(d.view, &g[9]).gradients->fill, 0).ink,
                 LITRYN_INK_GRAY, 0, 0, 4000, 0, 0, 0) &&
          ink_is(&STOP(d.view, &GRAPHIC_PARTS(d.view, &g[9]).gradients->fill, 1).ink,
                 LITRYN_INK_GRAY, 0, 0, 1000, 0, 0, 0));
    /* Grey beside CMYK is black ink. */
    CHECK(ink_is(&STOP(d.view, &GRAPHIC_PARTS(d.view, &g[10]).gradients->fill, 0).ink,
                 LITRYN_INK_CMYK, 0, 0, 0, 0, 0, 4000));
    doc_close(&d);

    /* A derived value is computed exactly and rounded once. A tint of grey is a share of black:
     * (gray: 60%) at 50% is grey 30%, previewed as 255 * 0.7 = 178.5, rounded up to 179, where the
     * same tint taken over its sRGB preview (153) would be 178. Any exact amount is admitted, here
     * one of denominator 10^16, a third of a whole to sixteen places. */
    CHECK(doc_open(&d, "\\let(g:\\tint((gray:60%),amount:50%),"
                       "k:\\tint(black,amount:33.33333333333333%),"
                       "r:\\tint((r:0,g:0,b:0),amount:33.33333333333333%),"
                       "w:\\tint(registration,amount:33.33333333333333%))\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.value_count == 4);
    CHECK(ink_is(&d.view.values[0].ink, LITRYN_INK_GRAY, 0, 0, 3000, 0, 0, 0) &&
          d.view.values[0].rgb == 0xb3b3b3u);
    CHECK(ink_is(&d.view.values[1].ink, LITRYN_INK_CMYK, 0, 0, 0, 0, 0, 3333) &&
          d.view.values[1].rgb == 0xaaaaaau);
    CHECK(d.view.values[2].rgb == 0xaaaaaau && !d.view.values[2].ink.space);
    CHECK(ink_is(&d.view.values[3].ink, LITRYN_INK_REGISTRATION, 0, 0, 3333, 0, 0, 0));
    doc_close(&d);

    static const struct
    {
        const char *source;
        litryn_publishing_hint hint;
    } refused[] = {
        /* A share out of range; a spot without its fallback, with one not CMYK, unnamed, with a
         * name PDF reserves, or two of one name; Lab out of range; a tint past whole. */
        {"\\let(c:(c:120%,m:0%,y:0%,k:0%))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(c:(c:10%,m:0%,y:0%,k:0.5))\n", LITRYN_PUBLISHING_HINT_COLOR},
        /* Finer than an ink keeps: refused, never rounded (VALUE_MATRIX). */
        {"\\let(c:(c:12.345%,m:0%,y:0%,k:0%))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(g:(gray:33.333%))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(l:(l:60.125,a:0,b:0))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(l:(l:60,a:0.005,b:0))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(s:(spot:\"Ink\"))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(s:(spot:\"Ink\",fallback:(r:1,g:2,b:3)))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(s:(spot:\"\",fallback:(c:1%,m:0%,y:0%,k:0%)))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(s:(spot:\"All\",fallback:(c:1%,m:0%,y:0%,k:0%)))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(s:(spot:\"Ink\",fallback:(c:1%,m:0%,y:0%,k:0%)),"
         "t:(spot:\"Ink\",fallback:(c:2%,m:0%,y:0%,k:0%)))\n",
         LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(l:(l:150,a:0,b:0))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(l:(l:50,a:-200,b:0))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(l:(l:50%,a:0,b:0))\n", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(t:\\tint((c:10%,m:0%,y:0%,k:0%),amount:150%))\n", LITRYN_PUBLISHING_HINT_COLOR},
        /* A gradient in two spaces, two spot inks, or a spot beside black. */
        {"\\let(g:\\linear-gradient([(c:10%,m:0%,y:0%,k:0%),(r:1,g:2,b:3)]))\n",
         LITRYN_PUBLISHING_HINT_GRADIENT},
        {"\\let(a:(spot:\"A\",fallback:(c:1%,m:0%,y:0%,k:0%)),b:(spot:\"B\",fallback:(c:1%,m:0%,"
         "y:0%,k:0%)),g:\\linear-gradient([a,b]))\n",
         LITRYN_PUBLISHING_HINT_GRADIENT},
        {"\\let(a:(spot:\"A\",fallback:(c:1%,m:0%,y:0%,k:0%)),g:\\linear-gradient([a,black]))\n",
         LITRYN_PUBLISHING_HINT_GRADIENT},
        {"\\let(g:\\linear-gradient([(l:50,a:0,b:0),(c:1%,m:0%,y:0%,k:0%)]))\n",
         LITRYN_PUBLISHING_HINT_GRADIENT},
        /* Overprint is a word a shape takes; a line overprints its stroke only. */
        {"\\page(p,width:4in,height:4in){" BOX "fill:black,overprint:maybe)}\n",
         LITRYN_PUBLISHING_HINT_OVERPRINT},
        {"\\page(p,width:4in,height:4in){\\line(x:0in,y:0in,to:(x:1in,y:0in),overprint:fill)}\n",
         LITRYN_PUBLISHING_HINT_OVERPRINT},
        {"\\document(cmyk-profile:\"press.png\")\n", LITRYN_PUBLISHING_HINT_PROFILE_PATH},
        {"\\document(cmyk-profile:3)\n", LITRYN_PUBLISHING_HINT_PROFILE_PATH},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(outcome_is(refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED, refused[i].hint));
    }
    /* A spot ink's name runs to PDF's 127 bytes for a name, and no further. */
    {
        char longest[512];
        char name[129];
        memset(name, 'n', 127);
        name[127] = 0;
        snprintf(longest, sizeof(longest),
                 "\\let(s:(spot:\"%s\",fallback:(c:1%%,m:0%%,y:0%%,k:0%%)))\n"
                 "\\page(p,width:4in,height:4in){" BOX "fill:s)}\n",
                 name);
        CHECK(doc_open(&d, longest));
        CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.spot_count == 1 &&
              !strcmp(d.view.spots[0].name, name) && !strcmp(d.view.values[0].spot_name, name));
        doc_close(&d);
        name[127] = 'n';
        name[128] = 0;
        snprintf(longest, sizeof(longest),
                 "\\let(s:(spot:\"%s\",fallback:(c:1%%,m:0%%,y:0%%,k:0%%)))\n", name);
        CHECK(outcome_is(longest, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR));
    }
    /* The profile is a project file located as a font is: missing, not a CMYK ICC profile, or
     * one whose header says so. */
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(doc_open(&d, "\\document(cmyk-profile:\"press.icc\")\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
          d.report.hint == LITRYN_PUBLISHING_HINT_FILE_MISSING &&
          d.report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING &&
          d.report.dependency.asset && !strcmp(d.report.dependency.path, "press.icc"));
    unsigned char profile[132] = {0, 0, 0, 132};
    memcpy(profile + 12, "prtr", 4);
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    unsigned char rgb_profile[132];
    memcpy(rgb_profile, profile, sizeof(rgb_profile));
    memcpy(rgb_profile + 16, "RGB ", 4);
    CHECK(litryn_library_bank_supply_asset(bank, "rgb.icc", rgb_profile, sizeof(rgb_profile)) ==
          LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "short.icm", profile, 100) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "press.icc", profile, sizeof(profile)) ==
          LITRYN_OK);
    static const char *const files[] = {"rgb.icc", "short.icm", "press.icc"};
    for (size_t i = 0; i < 3; ++i)
    {
        char source[96];
        snprintf(source, sizeof(source), "\\document(cmyk-profile:\"%s\")\n", files[i]);
        litryn_publishing_report built = {0};
        doc e;
        CHECK(doc_open(&e, source));
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), e.source, ID, e.authored,
                                                NULL, bank, &built) == LITRYN_OK);
        if (i < 2)
        {
            /* A file that is no CMYK profile stands in: the option naming it is left out, as if
             * not written, and listed at its value. */
            litryn_publishing_view view;
            CHECK(built.outcome == LITRYN_PUBLISHING_READY &&
                  litryn_publishing_get(built.result, &view) == LITRYN_OK &&
                  !view.cmyk_profile[0] && view.problem_count == 1 &&
                  view.problems[0].hint == LITRYN_PUBLISHING_HINT_PROFILE_FORM &&
                  view.problems[0].origin.start == strlen("\\document(cmyk-profile:"));
        }
        else
        {
            litryn_publishing_view view;
            CHECK(built.outcome == LITRYN_PUBLISHING_READY &&
                  litryn_publishing_get(built.result, &view) == LITRYN_OK &&
                  !strcmp(view.cmyk_profile, "press.icc") && view.cmyk_profile_origin.length);
            litryn_library_asset asset;
            CHECK(litryn_library_bank_asset(bank, "press.icc", &asset) &&
                  !memcmp(asset.digest, view.cmyk_profile_digest, 32));
        }
        litryn_publishing_report_destroy(&built);
        doc_close(&e);
    }
    doc_close(&d);
    /* `overprint` in an object style: the text class's name, read for a drawn shape as its own,
     * its own option first, then its style's, then a `for:` style's. */
    CHECK(doc_open(&d, "\\style(inked,overprint:fill)\n\\style(for:\\ellipse,overprint:stroke)\n"
                       "\\page(p,width:4in,height:4in){\n" BOX "fill:black,style:inked)\n" BOX
                       "fill:black,style:inked,overprint:none)\n"
                       "\\ellipse(x:0in,y:0in,width:1in,height:1in,fill:black)\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 3 &&
          d.view.graphics[0].overprint == LITRYN_PUBLISHING_FILLED &&
          !d.view.graphics[1].overprint &&
          d.view.graphics[2].overprint == LITRYN_PUBLISHING_STROKED);
    doc_close(&d);
    litryn_library_bank_destroy(bank);
    puts("PASS print colour: CMYK, grey, Lab and spot inks, tints, gradients in one space, "
         "overprint, the CMYK profile; misuse located");
    return true;
}

#undef BOX

/* Page numbers (LANGUAGE §7): every page counts in page order; numbering is the page's, its
 * paginate's or the document's, start: sets the count, and each page has its label, a format's
 * `{{` and `}}` a brace. */
static bool page_numbers(void)
{
    doc d;
    CHECK(doc_open(&d, "\\document(width:4in,height:4in,numbering:upper-roman)\n"
                       "\\page(cover,numbering:none)\n"
                       "\\paginate(front,numbering:roman){Preface.}\n"
                       "\\paginate(body,start:1,numbering:\"{{A}}-{n}\"){Body.\n\n"
                       "\\page(plate,numbering:\"{n:*}\")\n\nMore.}\n"
                       "\\page(index)\n"
                       "\\page(late,start:27,numbering:alpha)\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 6);
    static const char *const labels[] = {"", "ii", "{A}-1", "\xe2\x80\xa0", "III", "aa"};
    static const unsigned numbers[] = {1, 2, 1, 2, 3, 27};
    for (size_t i = 0; i < 6; ++i)
    {
        if (strcmp(litryn_publishing_page_at(d.view.order, i).label, labels[i]) ||
            litryn_publishing_page_at(d.view.order, i).number != numbers[i])
        {
            fprintf(stderr, "page %zu: %s %u\n", i,
                    litryn_publishing_page_at(d.view.order, i).label,
                    litryn_publishing_page_at(d.view.order, i).number);
        }
        CHECK(!strcmp(litryn_publishing_page_at(d.view.order, i).label, labels[i]) &&
              litryn_publishing_page_at(d.view.order, i).number == numbers[i]);
    }
    CHECK(litryn_publishing_page_definition_at(d.view.order, 2)->label_prefix ==
          4); /* `{{` and `}}` are one brace each. */
    doc_close(&d);

    /* Misuse is located: no style, start 0, numbering twice; a format's own fault (text after
     * the number, a placeholder a page does not take) is a page format's problem. */
    static const struct
    {
        const char *text;
        litryn_publishing_hint hint;
    } refused[] = {
        {"\\page(p,width:4in,height:4in,numbering:greek)\n", LITRYN_PUBLISHING_HINT_NUMBERING},
        {"\\page(p,width:4in,height:4in,numbering:\"{n} of\")\n",
         LITRYN_PUBLISHING_HINT_PAGE_FORMAT},
        {"\\page(p,width:4in,height:4in,numbering:\"{1}.{n}\")\n",
         LITRYN_PUBLISHING_HINT_PAGE_FORMAT},
        {"\\page(p,width:4in,height:4in,numbering:\"{n:x}\")\n",
         LITRYN_PUBLISHING_HINT_PAGE_FORMAT},
        {"\\page(p,width:4in,height:4in,start:0)\n", LITRYN_PUBLISHING_HINT_NUMBERING},
        {"\\page(p,width:4in,height:4in,start:1.5)\n", LITRYN_PUBLISHING_HINT_NUMBERING},
        {"\\paginate(t,width:4in,height:4in,numbering:3){A}\n", LITRYN_PUBLISHING_HINT_NUMBERING},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(outcome_is(refused[i].text, LITRYN_PUBLISHING_UNSUPPORTED, refused[i].hint));
    }
    puts("PASS page numbers: labels by producer, start, formats, located refusals");
    return true;
}

/* Page ids in page order, joined with spaces. */
static bool page_order(const doc *d, const char *expected)
{
    char ids[512] = {0};
    size_t used = 0;
    for (size_t k = 0; k < d->view.page_count && used < sizeof(ids); ++k)
    {
        used += (size_t)snprintf(ids + used, sizeof(ids) - used, "%s%s", k ? " " : "",
                                 litryn_publishing_page_at(d->view.order, k).id);
    }
    if (strcmp(ids, expected))
    {
        fprintf(stderr, "pages [%s], expected [%s]\n", ids, expected);
        return false;
    }
    return true;
}

/* An exact length in inches, a/b. */
static bool inches(litryn_quantity_length l, litryn_u64 numerator, litryn_u64 denominator,
                   bool negative)
{
    return l.absolute.numerator == numerator &&
           (numerator == 0 ||
            (l.absolute.denominator == denominator && l.absolute.negative == negative));
}

/* A spread written in a paginate's text (LANGUAGE §4 rule 3) is placed after the page its
 * position falls on, its pages inheriting the paginate's paper; with a binding it follows once a
 * left page is next, the text filling the page before it, and when the text ends first one blank
 * page stands before it. */
static bool spread_in_text(void)
{
    static const char *const source =
        "\\paginate(t,width:5in,height:7in){a\n\n\\spread{\\page(l)\n\\page(r)}\n\nb}\n";
    static const char *const bound =
        "\\document(binding:left,margin:(inside:1in,outside:0.5in),bleed:(inside:0in,outside:1in/"
        "8),slug:(outside:1in/4))\n"
        "\\paginate(t,width:5in,height:7in){a\n\n\\spread{\\page(l)\n\\page(r)}\n\nb}\n";

    struct
    {
        const char *source;
        unsigned count, after;
        const char *order;
    } cases[] = {
        {source, 3, 2, "@t/1 @t/2 l r @t/3"},   {bound, 3, 1, "@t/1 l r @t/2 @t/3"},
        {bound, 3, 2, "@t/1 @t/2 @t/3 l r"},    {bound, 4, 2, "@t/1 @t/2 @t/3 l r @t/4"},
        {bound, 2, 2, "@t/1 @t/2 @blank1 l r"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        doc d;
        const unsigned counts[] = {cases[i].count};
        const unsigned after[] = {cases[i].after, cases[i].after};
        const litryn_publishing_occurrences resolved = {
            .counts = counts, .count = 1, .after = after, .after_count = 2};
        CHECK(doc_open(&d, cases[i].source));
        d.counts = &resolved;
        CHECK(doc_build(&d));
        if (d.report.outcome != LITRYN_PUBLISHING_READY)
        {
            fprintf(stderr, "case %zu: outcome %d hint %d at %zu+%zu\n", i, (int)d.report.outcome,
                    (int)d.report.hint, d.report.origin.start, d.report.origin.length);
            return false;
        }
        CHECK(page_order(&d, cases[i].order));
        for (size_t k = 0; k < d.view.page_count; ++k)
        {
            const litryn_publishing_page_view p_place = litryn_publishing_page_at(d.view.order, k);
            const litryn_publishing_page *p = p_place.definition;
            CHECK(p->paper);
            for (size_t j = 0; j < k; ++j)
            {
                const litryn_publishing_page *q =
                    litryn_publishing_page_definition_at(d.view.order, j);
                const bool share =
                    p->sequence != SIZE_MAX && p->sequence == q->sequence && p->side == q->side;
                CHECK((p->paper == q->paper) == share);
            }
            if (p->side)
            {
                const size_t outside = p->side == LITRYN_PUBLISHING_SIDE_LEFT ? 3u : 1u;
                CHECK(inches(p->paper->slug[outside], 1, 4, false));
                if (p->sequence != SIZE_MAX)
                {
                    CHECK(inches(p->paper->margins[outside], 1, 2, false));
                    CHECK(inches(p->paper->bleed[outside], 1, 8, false));
                }
            }
            if (p_place.id[0] == 'l' || p_place.id[0] == 'r')
            {
                /* The paginate's paper, and the spread's call for its text to skip. */
                CHECK(p->in_spread && p->inserted == 1 && inches(p->paper->width, 5, 1, false) &&
                      litryn_authored_handle_is_valid(p->call));
                CHECK(p_place.id[0] == 'r' || p->spread.length);
                CHECK(!litryn_publishing_page_definition_at(d.view.order, 0)->side ||
                      (p_place.id[0] == 'l') == (p->side == LITRYN_PUBLISHING_SIDE_LEFT));
            }
        }
        /* The blank page before it at the text's end, as a side break's, warns of nothing. */
        CHECK(d.view.warning_count == 0);
        doc_close(&d);
    }
    /* The spread waits for a left page. The earlier page stays put, the later
     * one follows the spread, and sizing can still find all four by source order. */
    {
        doc d;
        const unsigned counts[] = {3};
        const unsigned after[] = {1, 1, 1, 1};
        const litryn_publishing_occurrences resolved = {
            .counts = counts, .count = 1, .after = after, .after_count = 4};
        CHECK(doc_open(&d, "\\document(binding:left)\n"
                           "\\paginate(t,width:5in,height:7in){a\n\n\\page(before){}\n\n"
                           "\\spread{\\page(l)\n\\page(r)}\n\n\\page(last){}\n\nb}\n"));
        d.counts = &resolved;
        CHECK(doc_build(&d) && d.report.outcome == LITRYN_PUBLISHING_READY);
        CHECK(page_order(&d, "@t/1 before @t/2 l r last @t/3"));
        /* Each odd number of inserted pages returns the next occurrence
         * to the same physical side, even across a spread. */
        CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->paper ==
                  litryn_publishing_page_definition_at(d.view.order, 2)->paper &&
              litryn_publishing_page_definition_at(d.view.order, 2)->paper ==
                  litryn_publishing_page_definition_at(d.view.order, 6)->paper &&
              litryn_publishing_page_definition_at(d.view.order, 1)->paper !=
                  litryn_publishing_page_definition_at(d.view.order, 0)->paper);
        CHECK(d.view.insertion_count == 4 && d.view.insertions[0] == 1 &&
              d.view.insertions[1] == 3 && d.view.insertions[2] == 4 && d.view.insertions[3] == 5);
        doc_close(&d);
    }
    puts("PASS spread in text: after its page, on a left page with a binding, inheriting paper");
    return true;
}

/* Optional ids (LANGUAGE §3): a paginate and a page written without an id are `@paginateN` and
 * `@pageN`, numbered in source order among the id-less ones of their kind, in a spread and in a
 * paginate's text too; a named one keeps its name, and generated pages are named after their
 * paginate's id. An id-less paginate's text is `@@paginateN`, never a frame's own text `@` + id. */
static bool optional_ids(void)
{
    static const char *const source =
        "\\page(width:5in,height:7in){}\n"
        "\\paginate(width:5in,height:7in){a\n\n\\page{}\n\nb}\n"
        "\\paginate(named,width:5in,height:7in){c}\n"
        "\\paginate(width:5in,height:7in){d}\n"
        "\\spread{\\page(width:5in,height:7in){}\n\\page(right,width:5in,height:7in){}}\n"
        "\\page(width:5in,height:7in){\\frame(paginate1,x:0in,y:0in,width:1in,height:1in){e}\n"
        "\\frame(page1,x:1in,y:0in,width:1in,height:1in){f}}\n";
    doc d;
    const unsigned counts[] = {2, 1, 1};
    const unsigned after[] = {1, 1};
    const litryn_publishing_occurrences resolved = {
        .counts = counts, .count = 3, .after = after, .after_count = 2};
    CHECK(doc_open(&d, source));
    d.counts = &resolved;
    CHECK(doc_build(&d));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(page_order(&d, "@page1 @@paginate1/1 @page2 @@paginate1/2 @named/1 @@paginate2/1 "
                         "@page3 right @page4"));
    CHECK(d.view.sequence_count == 3 && !strcmp(d.view.sequences[0].id, "@paginate1") &&
          !strcmp(d.view.sequences[0].story_id, "@@paginate1") &&
          !strcmp(d.view.sequences[1].id, "named") &&
          !strcmp(d.view.sequences[2].id, "@paginate2"));
    doc_close(&d);
    puts("PASS optional ids: id-less paginates and pages are numbered in source order");
    return true;
}

static bool spreads(void)
{
    doc d;
    CHECK(doc_open(&d, "\\spread{\n"
                       "\\page(l,width:4in,height:4in){" RECT(
                           "a") "}\n"
                                "\\page(r,width:4in,height:4in)\n"
                                "\\rectangle(x:3in,y:2in,width:2in,height:1in,"
                                "fill:(r:1,g:2,b:3))\n"
                                "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 2);
    CHECK(drawn(&d, 0, "a [@spread1]") && drawn(&d, 1, "[@spread1]"));
    /* The right page uses it 4in to the left. */
    size_t uses = 0;
    for (size_t i = 0; i < d.view.placement_count; ++i)
    {
        const litryn_publishing_placement *p = &d.view.placements[i];
        if (!strcmp(p->artwork_id, "@spread1"))
        {
            CHECK(p->use && (uses ? p->at[0].absolute.negative && p->at[0].absolute.numerator == 4
                                  : !p->at[0].absolute.numerator));
            ++uses;
        }
    }
    CHECK(uses == 2);
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        if (d.view.nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE)
        {
            char subject[32];
            snprintf(subject, sizeof(subject), "#%zu", i);
            CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {subject}},
                          LITRYN_PUBLISHING_TREE_DERIVED));
        }
    }
    doc_close(&d);
    /* A column stacks them; free places each by its own x and y. */
    CHECK(doc_open(&d, "\\spread(arrange:free){\n"
                       "\\page(l,width:4in,height:4in)\n"
                       "\\page(r,width:4in,height:4in,x:5in,y:1in)\n"
                       "\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                       "fill:(r:1,g:2,b:3))\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(
        litryn_publishing_page_definition_at(d.view.order, 1)->in_spread &&
        inches(litryn_publishing_page_definition_at(d.view.order, 1)->spread_at[0], 5, 1, false) &&
        inches(litryn_publishing_page_definition_at(d.view.order, 1)->spread_at[1], 1, 1, false) &&
        !litryn_publishing_page_definition_at(d.view.order, 0)->spine &&
        !litryn_publishing_page_definition_at(d.view.order, 1)->spine);
    doc_close(&d);
    /* Bleed exists only on a spread's outer edges (LANGUAGE §7, §12): `area: bleed` stops at
     * the spine. In a row the pages meet left and right, in a column top and bottom, free where
     * they touch. */
    CHECK(doc_open(&d,
                   "\\document(bleed:1in/8)\n\\spread{\n"
                   "\\page(l,width:4in,height:4in){\\rectangle(area:bleed,fill:(r:1,g:2,b:3))}\n"
                   "\\page(m,width:4in,height:4in)\n"
                   "\\page(r,width:4in,height:4in)}\n"
                   "\\page(alone,width:4in,height:4in)\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->spine == 2 &&
          litryn_publishing_page_definition_at(d.view.order, 1)->spine == 10 &&
          litryn_publishing_page_definition_at(d.view.order, 2)->spine == 8);
    CHECK(inches(litryn_publishing_page_definition_at(d.view.order, 0)->paper->bleed[1], 0, 1,
                 false) &&
          inches(litryn_publishing_page_definition_at(d.view.order, 0)->paper->bleed[3], 1, 8,
                 false) &&
          inches(litryn_publishing_page_definition_at(d.view.order, 1)->paper->bleed[3], 0, 1,
                 false) &&
          inches(litryn_publishing_page_definition_at(d.view.order, 1)->paper->bleed[0], 1, 8,
                 false) &&
          inches(litryn_publishing_page_definition_at(d.view.order, 2)->paper->bleed[1], 1, 8,
                 false) &&
          inches(litryn_publishing_page_definition_at(d.view.order, 3)->paper->bleed[1], 1, 8,
                 false) &&
          !litryn_publishing_page_definition_at(d.view.order, 3)->in_spread);
    CHECK(inches(d.view.graphics[0].lengths[0], 1, 8, true) &&
          inches(d.view.graphics[0].lengths[2], 33, 8, false) &&
          inches(d.view.graphics[0].lengths[3], 17, 4, false));
    doc_close(&d);
    CHECK(doc_open(&d, "\\document(bleed:1in/8)\n\\spread(arrange:column){\n"
                       "\\page(t,width:4in,height:4in)\n\\page(b,width:4in,height:4in)}\n"));
    CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->spine == 4 &&
          litryn_publishing_page_definition_at(d.view.order, 1)->spine == 1 &&
          inches(litryn_publishing_page_definition_at(d.view.order, 1)->spread_at[1], 4, 1, false));
    doc_close(&d);
    CHECK(doc_open(&d, "\\document(bleed:1in/8)\n\\spread(arrange:free){\n"
                       "\\page(l,width:4in,height:4in)\n"
                       "\\page(r,width:4in,height:4in,x:4in,y:1in)}\n"));
    CHECK(litryn_publishing_page_definition_at(d.view.order, 0)->spine == 2 &&
          litryn_publishing_page_definition_at(d.view.order, 1)->spine == 8);
    doc_close(&d);
    /* One page is no spread; x and y belong to a free spread's pages; no other arrangement. */
    CHECK(outcome_is("\\spread{\\page(l,width:4in,height:4in)}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_SPREAD));
    CHECK(outcome_is("\\page(l,width:4in,height:4in,x:1in)\n", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_PAGE_PLACE));
    CHECK(outcome_is("\\spread(arrange:fan){\\page(l,width:4in,height:4in)\n"
                     "\\page(r,width:4in,height:4in)}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND));
    puts("PASS spreads: pages side by side, children across them, read-only on each page");
    return true;
}

/* Renames and logical order are independent of paint. */
static bool renames_and_reading_order_do_not_restack(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(s,through:[a]){x}\n"
                       "\\story(r,through:[b]){y}\n" PAGE
                       "{\n  " TEXT("a") "\n  " TEXT("b") "\n  " RECT("c") "\n}\n"));
    CHECK(drawn(&d, 0, "a b c"));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"a"}, .name = "zz"}));
    CHECK(drawn(&d, 0, "zz b c"));
    doc_close(&d);
    /* The same drawings under an explicit reversed reading order. */
    CHECK(doc_open(&d, "\\document(reading-order:[r,s])\n"
                       "\\story(s,through:[a]){x}\n"
                       "\\story(r,through:[b]){y}\n" PAGE
                       "{\n  " TEXT("a") "\n  " TEXT("b") "\n  " RECT("c") "\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "a b c"));
    doc_close(&d);
    return true;
}

static bool rename_updates_references_or_refuses(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(b,through:[]){y}\n"
                       "\\story(s,through:[a,b]){x}\n" PAGE "{\n"
                       "  \\frame(a,x:1in,y:1in,width:2in,height:2in)\n"
                       "  " TEXT("b") "\n}\n" SHARED));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_DUPLICATE); /* Story b is declared twice. */
    doc_close(&d);
    CHECK(doc_open(&d, "\\story(t,through:[a,b2]){x}\n" PAGE "{\n"
                       "  \\frame(a,x:1in,y:1in,width:2in,height:2in)\n"
                       "  " TEXT("b2") "\n}\n" SHARED "\\page(o,width:8in,height:9in){" RECT(
                           "pin") "\n" RECT("pin2") "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(accepted(&d,
                   (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"b2"}, .name = "tail"}));
    char *text = doc_text(&d);
    CHECK(text && strstr(text, "through:[a,tail]") && !strstr(text, "b2"));
    free(text);
    CHECK(drawn(&d, 1, "[back] [q] @@b/1/q/n @b/1") && drawn(&d, 2, "pin pin2"));
    /* A name another of the document's objects has is taken, one inside an artwork is not: those
     * are the artwork's own; `none` is no name; a shape written without one has none to change. */
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"a"}, .name = "tail"},
                  LITRYN_PUBLISHING_TREE_NAME_TAKEN));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"a"}, .name = "n"}));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"n"}, .name = "a"}));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"a"}, .name = "none"},
                  LITRYN_PUBLISHING_TREE_NAME_INVALID));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"pin"}, .name = "p2"},
                  LITRYN_PUBLISHING_TREE_DERIVED));
    doc_close(&d);
    /* A frame's id is its subject, and Rename writes it there; a frame holding its own text may
     * have none, and then there is nothing to rename. */
    CHECK(doc_open(&d, PAGE "{\n  \\frame(own,x:1in,y:1in,width:2in,height:1in){A}\n"
                            "  \\frame(x:1in,y:3in,width:2in,height:1in){B}\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "own @frame1"));
    CHECK(accepted(
        &d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"own"}, .name = "kept"}));
    text = doc_text(&d);
    CHECK(text && strstr(text, "\\frame(kept,x:1in") && !strstr(text, "own"));
    free(text);
    CHECK(refused(
        &d, (action){.kind = LITRYN_PUBLISHING_TREE_RENAME, .ids = {"@frame1"}, .name = "named"},
        LITRYN_PUBLISHING_TREE_DERIVED));
    doc_close(&d);
    return true;
}

static const char three[] = "-- head\r\n" PAGE "{\r\n  " RECT("a") "\r\n  -- between\r\n  " RECT(
    "b") "\r\n  " RECT("c") "\r\n  " RECT("d") "\r\n}\r\n-- tail\r\n";

/* Group and Ungroup keep every byte but the indentation of the lines moved, and the leaf order. */
static bool group_and_ungroup_preserve_order_and_bytes(void)
{
    doc d, original;
    CHECK(doc_open(&d, three));
    CHECK(doc_open(&original, three));
    CHECK(drawn(&d, 0, "a b c d"));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"b", "c"}}));
    CHECK(doc_is(&d, "-- head\r\n" PAGE "{\r\n  " RECT(
                         "a") "\r\n  -- between\r\n  "
                              "\\group{\r\n    " RECT("b") "\r\n    " RECT(
                                  "c") "\r\n  }\r\n  " RECT("d") "\r\n}\r\n-- tail\r\n"));
    CHECK(drawn(&d, 0, "a b c d"));
    CHECK(same_coordinates(&d, &original));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_UNGROUP, .ids = {group_key(&d, 0)}}));
    CHECK(doc_is(&d, three));
    /* Comments in the braces stay, now in the parent. */
    doc_close(&d);
    CHECK(doc_open(&d, PAGE "{\n  \\group{\n    -- kept\n    " RECT("a") "\n  }\n}\n"));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_UNGROUP, .ids = {group_key(&d, 0)}}));
    char *text = doc_text(&d);
    CHECK(text && strstr(text, "-- kept") && !strstr(text, "group"));
    free(text);
    CHECK(drawn(&d, 0, "a"));
    doc_close(&d);
    /* A comment in the argument list would be lost, so that refuses. */
    CHECK(doc_open(&d, PAGE "{\n  \\group(\n-- note\n x:0in){" RECT("a") "}\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_UNGROUP, .ids = {group_key(&d, 0)}},
                  LITRYN_PUBLISHING_TREE_COMMENT));
    doc_close(&d);
    doc_close(&original);
    return true;
}

/* A move keeps the declaration's own bytes, however it is wrapped: moving to the end of a body
 * and back gives back the document it started from. */
static bool moves_keep_wrapped_declarations_exact(void)
{
#define WRAPPED(id) \
    "\\rectangle(-- [" id "]\nx:1in,\n    " \
    "y:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))"
    static const char before[] = PAGE "{\n  " WRAPPED("a") "\n  " WRAPPED("b") "\n}\n";
    static const char after[] = PAGE "{\n  " WRAPPED("b") "\n  " WRAPPED("a") "\n}\n";
    doc d;
    CHECK(doc_open(&d, before));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"a"}}));
    CHECK(doc_is(&d, after));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"b"}}));
    CHECK(doc_is(&d, before));
    doc_close(&d);
#undef WRAPPED
    return true;
}

static bool invalid_grouping_refuses_atomically(void)
{
    doc d;
    CHECK(doc_open(&d, three));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a", "c"}},
                  LITRYN_PUBLISHING_TREE_NONCONTIGUOUS));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a", "a"}},
                  LITRYN_PUBLISHING_TREE_DUPLICATE));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a", "zz"}},
                  LITRYN_PUBLISHING_TREE_UNKNOWN));
    /* A group has no id (LANGUAGE §3): no name is a new group's. */
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a"}, .name = "b"},
                  LITRYN_PUBLISHING_TREE_NAME_INVALID));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a"}, .name = "fresh"},
                  LITRYN_PUBLISHING_TREE_NAME_INVALID));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {NULL}},
                  LITRYN_PUBLISHING_TREE_EMPTY));
    /* Stale revision: the graph is of an earlier source. */
    const litryn_source_edit edit = {
        .start = 0, .delete_length = 0, .insert = " ", .insert_length = 1};
    CHECK(litryn_source_apply(d.source, d.revision, &edit, 1) == LITRYN_OK);
    names ids;
    const action stale = {.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {"a"}};
    litryn_publishing_tree_request q = request_of(&stale, &ids);
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    CHECK(litryn_publishing_tree_action(litryn_allocator_system(), d.report.result, d.source, ID,
                                        d.revision, &q, &plan,
                                        &refusal) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(refusal == LITRYN_PUBLISHING_TREE_STALE && !plan.edits.data);
    doc_close(&d);
    /* Siblings of different parents, and ownership across pages and bodies. */
    CHECK(doc_open(&d, PAGE "{\\group{" RECT("a") "}\n" RECT(
                           "b") "}\n\\page(o,width:8in,height:9in){\\group"
                                "{" RECT("c") "}}\n\\paginate(f){x}\n"
                                              "\\page(k,width:8in,height:9in){\\group"
                                              "{" RECT("pin") "}}\n"));
    const char *g = group_key(&d, 0), *h = group_key(&d, 1);
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"a", "b"}},
                  LITRYN_PUBLISHING_TREE_NOT_SIBLINGS));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {"b"}, .target = h},
                  LITRYN_PUBLISHING_TREE_CROSS_OWNER));
    /* Each page's body is its own: nothing moves out of one into another's. */
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {"pin"}, .target = h},
                  LITRYN_PUBLISHING_TREE_CROSS_OWNER));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {g}, .target = "b"},
                  LITRYN_PUBLISHING_TREE_NOT_GROUP));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {g, "a"}},
                  LITRYN_PUBLISHING_TREE_ANCESTOR));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {"@f/1"}},
                  LITRYN_PUBLISHING_TREE_DERIVED));
    doc_close(&d);
    CHECK(doc_open(&d, PAGE "{\\group{\\group{" RECT("a") "}}}\n"));
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_MOVE,
                           .ids = {group_key(&d, 0)},
                           .target = group_key(&d, 1)},
                  LITRYN_PUBLISHING_TREE_CYCLE));
    doc_close(&d);
    return true;
}

/* Every failed reservation leaves both the plan and the source untouched. */
static bool action_allocation_failures(doc *d, action a)
{
    names ids;
    litryn_publishing_tree_request q = request_of(&a, &ids);
    labelled(d, &q, &ids);
    char *before = doc_text(d);
    CHECK(before);
    size_t attempts = 0;
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        test_allocator_state memory = {.fail_on_attempt = fail};
        litryn_publishing_arrange_plan plan = {0};
        litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_STALE;
        const litryn_result r =
            litryn_publishing_tree_action(test_allocator_make(&memory), d->report.result, d->source,
                                          ID, d->revision, &q, &plan, &refusal);
        if (!fail)
        {
            CHECK(r == LITRYN_OK && plan.edits.length && memory.attempts);
            attempts = memory.attempts;
            litryn_publishing_arrange_plan_destroy(&plan);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !plan.edits.data && !plan.bytes.data);
        }
        CHECK(!memory.metadata_error && !memory.live_count && doc_is(d, before));
    }
    free(before);
    return true;
}

static bool reparent_and_arrange_have_stated_positions(void)
{
    doc d;
    CHECK(doc_open(&d, PAGE "{\\group{" RECT("a") "}\\group(scale:200%){" RECT("b") "}}\n"));
    CHECK(action_allocation_failures(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MOVE,
                                                  .ids = {group_key(&d, 0)},
                                                  .target = group_key(&d, 1)}));
    doc_close(&d);
    CHECK(doc_open(&d, PAGE "{\n  " RECT("a") "\n  \\group{\n    " RECT("b") "\n    " RECT(
                           "c") "\n  }\n  " RECT("d") "\n}\n"));
    doc before;
    CHECK(doc_open(&before, PAGE "{\n  " RECT("a") "\n  \\group{\n    " RECT("b") "\n    " RECT(
                                "c") "\n  }\n  " RECT("d") "\n}\n"));
    /* Into a group: last among its children, coordinates unchanged, order may change. */
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {"a"}, .target = group_key(&d, 0)}));
    CHECK(drawn(&d, 0, "b c a d"));
    CHECK(same_coordinates(&d, &before));
    /* Out to the body: last, frontmost. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {"b"}}));
    CHECK(drawn(&d, 0, "c a d b"));
    /* Before a named sibling. */
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_MOVE, .ids = {"b"}, .before = group_key(&d, 0)}));
    CHECK(drawn(&d, 0, "b c a d"));
    /* Front and back are sibling-scoped: they never leave the group. */
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"c"}, .target = NULL}));
    CHECK(drawn(&d, 0, "b a c d"));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_BACK, .ids = {"c"}}));
    CHECK(drawn(&d, 0, "b c a d"));
    char *text = doc_text(&d);
    CHECK(text);
    /* Already at its place: no edit, no revision. */
    const litryn_u64 revision = d.revision;
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_BACK, .ids = {"c"}}));
    CHECK(doc_is(&d, text) && revision == d.revision);
    free(text);
    doc_close(&d);
    doc_close(&before);
    /* Bring to front with the arrange entry point stays sibling-scoped. */
    CHECK(doc_open(&d, PAGE "{\\group{" RECT("a") "\n" RECT("b") "}\n" RECT("c") "}\n"));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"a"}}));
    CHECK(drawn(&d, 0, "b a c"));
    doc_close(&d);
    return true;
}

/* Each placed object once; its contents never; one invalid member moves nothing. */
static bool translate_moves_each_object_once(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(s,through:[t]){x}\n" PAGE "{\n  \\group{\n    " RECT(
                           "a") "\n    "
                                "\\group{\n      " TEXT("t") "\n    }\n  }\n  " RECT("b") "\n}\n"));
    const litryn_quantity_length half = {.absolute = {1, 2, false}, .em = {0, 1, false}};
    const litryn_quantity_length quarter = {.absolute = {1, 4, false}, .em = {0, 1, false}};
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE,
                                .ids = {group_key(&d, 0)},
                                .dx = half,
                                .dy = quarter}));
    CHECK(length_is(d.view.graphics[0].lengths[0], 3, 2));
    CHECK(length_is(d.view.graphics[0].lengths[1], 5, 4));
    CHECK(length_is(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X], 3,
        2));
    CHECK(length_is(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_Y], 5,
        4));
    /* Width and height are not coordinates: they stay. The sibling outside stays too. */
    CHECK(length_is(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_WIDTH], 2,
        1));
    CHECK(length_is(d.view.graphics[1].lengths[0], 1, 1));
    CHECK(drawn(&d, 0, "a t b"));
    /* One invalid member refuses the whole move: b may leave the page, frame t may not. */
    const litryn_quantity_length back = {.absolute = {2, 1, true}, .em = {0, 1, false}};
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE,
                           .ids = {group_key(&d, 0), "b"},
                           .dx = back},
                  LITRYN_PUBLISHING_TREE_GEOMETRY));
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE,
                           .ids = {group_key(&d, 0), "a"},
                           .dx = half},
                  LITRYN_PUBLISHING_TREE_ANCESTOR));
    doc_close(&d);
    return true;
}

/* The whole source, as it now reads. */
static bool source_reads(const doc *d, const char *expected)
{
    char text[2048] = {0};
    const size_t n = litryn_source_length(d->source);
    CHECK(n < sizeof(text) && litryn_source_copy(d->source, d->revision, 0, n, text) == LITRYN_OK);
    if (strcmp(text, expected))
    {
        fprintf(stderr, "source:\n%s\nexpected:\n%s\n", text, expected);
    }
    return !strcmp(text, expected);
}

/* `#N` of the k-th drawn shape. */
static const char *graphic_key(const doc *d, size_t k)
{
    static char key[24];
    snprintf(key, sizeof(key), "#%zu", d->view.graphics[k].node);
    return key;
}

/* `#N` of the k-th path (`outlined` false) or the k-th drawn outline, a boolean's or a declared
 * one's (`outlined` true). */
static const char *path_key(const doc *d, size_t k, bool outlined)
{
    static char key[24];
    for (size_t i = 0; i < d->view.graphic_count; ++i)
    {
        const litryn_publishing_graphic *g = &d->view.graphics[i];
        if ((outlined ? g->shape != SIZE_MAX : g->kind == LITRYN_PUBLISHING_PATH) && !k--)
        {
            snprintf(key, sizeof(key), "#%zu", d->view.graphics[i].node);
            return key;
        }
    }
    return "#none";
}

/* Duplicate (LITRYN_PUBLISHING_TREE_COPY): a drawn shape's whole declaration after it at its
 * indentation, every option and a path's or a boolean's body kept, moved as a translate moves it
 * (a shape in a turned group in its group's coordinates); refused for what is no drawn shape and
 * for an arranged child. */
static bool copy_keeps_every_option(void)
{
    doc d;
    CHECK(doc_open(&d, PAGE
                   "{\n"
                   "  \\rectangle(x:1in,y:1in,width:1in,height:1in,corner:4pt,\n"
                   "    stroke:(paint:black,width:2pt,position:inside)) -- kept\n"
                   "  \\group(rotation:90deg){\\ellipse(x:2in,y:2in,width:1in,height:1in)}\n"
                   "  \\frame(f,x:1in,y:1in,width:1in,height:1in){F}\n"
                   "  \\group(arrange:row){\\rectangle(width:1in,height:1in)}\n"
                   "  \\path(x:3in,y:3in,stroke:black){\\move(x:0in,y:0in) \\to(x:1in,y:0in)}\n"
                   "  \\union(fill:black){\\rectangle(width:1in,height:1in) "
                   "\\ellipse(x:0.5in,width:1in,height:1in)}\n"
                   "}\n"));
    const litryn_quantity_length quarter = {.absolute = {1, 4, false}, .em = {0, 1, false}};
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_COPY, .ids = {"f"}, .dx = quarter},
                  LITRYN_PUBLISHING_TREE_NOT_SHARED));
    CHECK(refused(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_COPY, .ids = {graphic_key(&d, 2)}, .dx = quarter},
        LITRYN_PUBLISHING_TREE_COORDINATES));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_COPY}, LITRYN_PUBLISHING_TREE_EMPTY));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_COPY,
                                .ids = {graphic_key(&d, 0)},
                                .dx = quarter,
                                .dy = quarter}));
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_COPY, .ids = {graphic_key(&d, 2)}, .dx = quarter}));
    /* A path's segments and a boolean's shapes are its body: copied with it. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_COPY,
                                .ids = {path_key(&d, 0, false)},
                                .dy = quarter}));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_COPY,
                                .ids = {path_key(&d, 0, true)},
                                .dx = quarter}));
    CHECK(source_reads(&d, PAGE
                       "{\n"
                       "  \\rectangle(x:1in,y:1in,width:1in,height:1in,corner:4pt,\n"
                       "    stroke:(paint:black,width:2pt,position:inside))\n"
                       "  \\rectangle(x:1.25in,y:1.25in,width:1in,height:1in,corner:4pt,\n"
                       "    stroke:(paint:black,width:2pt,position:inside)) -- kept\n"
                       "  \\group(rotation:90deg){\\ellipse(x:2in,y:2in,width:1in,height:1in)\n"
                       "\\ellipse(x:2.25in,y:2in,width:1in,height:1in)}\n"
                       "  \\frame(f,x:1in,y:1in,width:1in,height:1in){F}\n"
                       "  \\group(arrange:row){\\rectangle(width:1in,height:1in)}\n"
                       "  \\path(x:3in,y:3in,stroke:black){\\move(x:0in,y:0in) \\to(x:1in,y:0in)}\n"
                       "  \\path(x:3in,y:3.25in,stroke:black){\\move(x:0in,y:0in) "
                       "\\to(x:1in,y:0in)}\n"
                       "  \\union(fill:black){\\rectangle(width:1in,height:1in) "
                       "\\ellipse(x:0.5in,width:1in,height:1in)}\n"
                       "  \\union(x:18pt,fill:black){\\rectangle(width:1in,height:1in) "
                       "\\ellipse(x:0.5in,width:1in,height:1in)}\n"
                       "}\n"));
    doc_close(&d);
    puts("PASS copy: a drawn shape's declaration after it, options and body kept, moved as "
         "translated");
    return true;
}

/* x and y default to 0 (LANGUAGE §12): a frame, a shape and an artwork use that
 * state neither stand at their parent's origin, and a move writes the axes that move, together,
 * where their options start (a list of their own for a use with none), an axis stated where it
 * stands, an unmoved one left unstated, never into a comment; a shape takes them first. */
static bool translate_writes_unstated_positions(void)
{
    doc d;
    CHECK(doc_open(&d, "\\artwork(m){\\rectangle(width:1in,height:1in)}\n"
                       "\\story(s,through:[t,u]){x}\n" PAGE "{\n"
                       "  \\frame(t,width:2in,height:2in)\n"
                       "  \\frame(u -- its text, all\n,width:1in,height:1in -- its note\n)\n"
                       "  \\rectangle(-- [a]\nwidth:1in,height:1in,fill:(r:1,g:2,b:3))\n"
                       "  \\rectangle(-- [b]\ny:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))\n"
                       "  \\m\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(length_is(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X], 0,
        1));
    CHECK(length_is(d.view.graphics[0].lengths[0], 0, 1));
    const litryn_quantity_length half = {.absolute = {1, 2, false}, .em = {0, 1, false}};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {"t"}, .dx = half, .dy = half}));
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {"u"}, .dx = half, .dy = zero}));
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {"b"}, .dx = half, .dy = zero}));
    size_t use = SIZE_MAX;
    for (size_t i = 0; i < d.view.node_count && use == SIZE_MAX; ++i)
    {
        use = d.view.nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE ? i : SIZE_MAX;
    }
    CHECK(use != SIZE_MAX);
    char key[24];
    snprintf(key, sizeof(key), "#%zu", use);
    CHECK(accepted(
        &d,
        (action){.kind = LITRYN_PUBLISHING_TREE_TRANSLATE, .ids = {key}, .dx = zero, .dy = half}));
    CHECK(doc_is(&d, "\\artwork(m){\\rectangle(width:1in,height:1in)}\n"
                     "\\story(s,through:[t,u]){x}\n" PAGE "{\n"
                     "  \\frame(t,x:0.5in,y:0.5in,width:2in,height:2in)\n"
                     "  \\frame(u -- its text, all\n,x:0.5in,width:1in,height:1in -- its note\n)\n"
                     "  \\rectangle(-- [a]\nwidth:1in,height:1in,fill:(r:1,g:2,b:3))\n"
                     "  \\rectangle(x:0.5in,-- [b]\ny:1in,width:1in,height:1in,"
                     "fill:(r:1,g:2,b:3))\n"
                     "  \\m(y: 36pt)\n"
                     "}\n"));
    doc_close(&d);
    return true;
}

/* Deleting frames repairs links and never touches story text or reading order. */
static bool delete_repairs_links_and_keeps_text(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(s,through:[a,b,c]){Kept text}\n" PAGE "{\n"
                       "  \\frame(a,x:1in,y:1in,width:1in,height:1in)\n"
                       "  \\group{\n"
                       "    \\frame(b,x:1in,y:1in,width:1in,height:1in)\n"
                       "  }\n"
                       "  \\frame(c,x:1in,y:1in,width:1in,height:1in)\n"
                       "}\n"));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {group_key(&d, 0)}}));
    CHECK(doc_is(&d, "\\story(s,through:[a,c]){Kept text}\n" PAGE "{\n"
                     "  \\frame(a,x:1in,y:1in,width:1in,height:1in)\n"
                     "  \\frame(c,x:1in,y:1in,width:1in,height:1in)\n"
                     "}\n"));
    /* Paint edits do not rethread: reversing siblings leaves next links alone. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {"a"}}));
    CHECK(drawn(&d, 0, "c a"));
    const litryn_publishing_story *story = d.view.stories;
    CHECK(!strcmp(litryn_publishing_frame_at(d.view.order, story->first_frame).id, "a"));
    CHECK(
        !strcmp(litryn_publishing_frame_at(
                    d.view.order, litryn_publishing_frame_at(d.view.order, story->first_frame).next)
                    .id,
                "c"));
    /* The last frame goes: the story stays, unplaced, with its text. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {"a", "c"}}));
    char *text = doc_text(&d);
    CHECK(text && strstr(text, "\\story(s,through:[]){Kept text}"));
    free(text);
    CHECK(d.view.stories[0].first_frame == SIZE_MAX);
    doc_close(&d);
    return true;
}

/* Grouping objects on a page written in a paginate's text never touches page order. */
static bool membership_is_not_page_order(void)
{
    doc d;
    CHECK(doc_open(&d, "\\page(a,width:8in,height:9in)\n"
                       "\\paginate(f){x\n"
                       "\n"
                       "\\page(w){\n"
                       "  " RECT("one") "\n  " RECT("two") "\n}\n"
                                                           "}\n"
                                                           "\\page(z,width:8in,height:9in)\n"));
    CHECK(d.view.page_count == 4);
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"one", "two"}}));
    CHECK(d.view.page_count == 4 && !strcmp(litryn_publishing_page_at(d.view.order, 0).id, "a") &&
          !strcmp(litryn_publishing_page_at(d.view.order, 2).id, "w") &&
          !strcmp(litryn_publishing_page_at(d.view.order, 3).id, "z"));
    CHECK(drawn(&d, 2, "one two"));
    /* Deleting the art leaves the written page, which the text holds. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {group_key(&d, 0)}}));
    CHECK(d.view.page_count == 4);
    doc_close(&d);
    return true;
}

/* The x of each drawn shape painted on a page, in whole inches, in paint order. */
static bool drawn_at(const doc *d, size_t page, const char *expected)
{
    char facts[256] = {0};
    size_t used = 0;
    for (size_t i = 0; i < litryn_publishing_page_at(d->view.order, page).layer_count; ++i)
    {
        const litryn_publishing_layer local = litryn_publishing_layer_at(&d->view, page, i);
        const litryn_publishing_layer *l = &local;
        if (l->kind == LITRYN_PUBLISHING_LAYER_GRAPHIC)
        {
            const litryn_quantity_rational x = d->view.graphics[l->object].lengths[0].absolute;
            used += (size_t)snprintf(facts + used, sizeof(facts) - used, "%s%llu", used ? " " : "",
                                     (unsigned long long)(x.numerator / x.denominator));
        }
    }
    if (strcmp(facts, expected))
    {
        fprintf(stderr, "page %zu paints shapes at [%s], expected [%s]\n", page, facts, expected);
        return false;
    }
    return true;
}

/* Planners that add objects write into the ordered bodies, frontmost. A new drawn shape has no
 * id: each is told by its x. */
static bool new_objects_enter_the_body_last(void)
{
    doc d;
    CHECK(doc_open(&d, "\\story(s,through:[]){x}\n" PAGE "\n"));
    litryn_publishing_graphic g = {.kind = LITRYN_PUBLISHING_RECTANGLE};
    g.page_id = "p";
    for (int i = 0; i < 5; ++i)
    {
        g.lengths[i] = (litryn_quantity_length){.absolute = {i < 4, 1, false}, .em = {0, 1, false}};
    }
    char bytes[4096];
    litryn_publishing_graphic_plan plan;
    CHECK(litryn_publishing_graphic_edit(d.report.result, d.source, ID, d.revision,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(litryn_source_apply(d.source, d.revision, plan.edits, plan.count) == LITRYN_OK);
    CHECK(doc_build(&d));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn_at(&d, 0, "1"));
    g.lengths[0].absolute.numerator = 2;
    CHECK(litryn_publishing_graphic_edit(d.report.result, d.source, ID, d.revision,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(litryn_source_apply(d.source, d.revision, plan.edits, plan.count) == LITRYN_OK);
    CHECK(doc_build(&d));
    CHECK(drawn_at(&d, 0, "1 2"));
    doc_close(&d);
    /* Into a body closing at an indentation of any width, here 700 spaces: the new record takes
     * it and two spaces more on each of its lines. */
    {
        char text[2048];
        char indent[701];
        memset(indent, ' ', 700);
        indent[700] = 0;
        CHECK(snprintf(text, sizeof(text),
                       "\\story(s,through:[]){x}\n" PAGE "{\n%s" RECT("0") "\n%s}\n", indent,
                       indent) < (int)sizeof(text));
        CHECK(doc_open(&d, text));
        g.lengths[0].absolute.numerator = 1;
        char *wide = malloc(65536);
        CHECK(wide);
        CHECK(litryn_publishing_graphic_edit(d.report.result, d.source, ID, d.revision,
                                             LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, wide, 65536,
                                             &plan, false, LITRYN_FORM_EXACT) == LITRYN_OK);
        CHECK(litryn_source_apply(d.source, d.revision, plan.edits, plan.count) == LITRYN_OK);
        free(wide);
        CHECK(doc_build(&d));
        CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
        char *after = doc_text(&d);
        char line[1600];
        snprintf(line, sizeof(line), "\n%s  \\rectangle(\n%s    x:", indent, indent);
        CHECK(after && strstr(after, line));
        free(after);
        doc_close(&d);
    }
    /* A generated page takes none: not the paginate's text, not its decorations. */
    CHECK(doc_open(&d, "\\artwork(band){" RECT("shared") "}\n"
                                                         "\\paginate(f,decorations:[band]){x}\n"));
    g.page_id = "@f/1";
    CHECK(litryn_publishing_graphic_edit(d.report.result, d.source, ID, d.revision,
                                         LITRYN_PUBLISHING_GRAPHIC_CREATE, &g, bytes, sizeof(bytes),
                                         &plan, true,
                                         LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Moving an object between pages moves its declaration, with its changes. */
    doc_close(&d);
    CHECK(doc_open(&d, PAGE "{" RECT("x") "\n" RECT("y") "}\n\\page(o,width:8in,height:9in)\n"));
    char key[KEY] = "x";
    label_key(&d, key);
    g.id = key;
    g.page_id = "o";
    g.lengths[0].absolute.numerator = 1;
    g.rgb[0] = 9;
    CHECK(litryn_publishing_graphic_edit(d.report.result, d.source, ID, d.revision,
                                         LITRYN_PUBLISHING_GRAPHIC_UPDATE, &g, bytes, sizeof(bytes),
                                         &plan, true, LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(litryn_source_apply(d.source, d.revision, plan.edits, plan.count) == LITRYN_OK);
    CHECK(doc_build(&d));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "y"));
    CHECK(drawn(&d, 1, "x"));
    doc_close(&d);
    return true;
}

/* Detach a decoration copy (LANGUAGE §7): the copy paints where the decoration did, its ids
 * made unique, and the page's list keeps the others as written. */
static bool detach_paints_where_the_decoration_did(void)
{
#define BAND \
    "\\artwork(band){\n  " RECT("b") "\n  \\frame(folio,x:1in,y:8in,width:2in,height:1in){Page " \
                                     "\\page-number}\n}\n\\artwork(rule){\n  " RECT("r") "\n}\n"
    doc d;
    CHECK(doc_open(&d, BAND PAGE_WITH("decorations:[rule, band]") "{\n  " RECT("a") "\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "[rule] [band] @p/band/folio a"));
    /* A later decoration paints over this one: detach that one first. */
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "rule"},
                  LITRYN_PUBLISHING_TREE_DECORATION_ORDER));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "x"},
                  LITRYN_PUBLISHING_TREE_UNKNOWN));
    CHECK(accepted(&d,
                   (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "band"}));
    CHECK(doc_is(&d, BAND PAGE_WITH("decorations:rule") "{\n  " RECT(
                         "b") "\n  \\frame(folio-2,x:1in,y:8in,width:2in,height:1in){Page "
                              "\\page-number}\n  " RECT("a") "\n}\n"));
    CHECK(drawn(&d, 0, "[rule] b folio-2 a"));
    CHECK(accepted(&d,
                   (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "rule"}));
    CHECK(drawn(&d, 0, "r b folio-2 a"));
    CHECK(doc_is(&d, BAND PAGE_WITH("decorations:none") "{\n  " RECT("r") "\n  " RECT(
                         "b") "\n  \\frame(folio-2,x:1in,y:8in,width:2in,height:1in){Page "
                              "\\page-number}\n  " RECT("a") "\n}\n"));
    doc_close(&d);
    /* An inherited list becomes the page's own, without the one detached; a page with no body
     * gains one. */
    CHECK(doc_open(&d, BAND "\\document(decorations:[rule, band])\n" PAGE "\n"));
    CHECK(drawn(&d, 0, "[rule] [band] @p/band/folio"));
    CHECK(accepted(&d,
                   (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "band"}));
    CHECK(drawn(&d, 0, "[rule] b folio-2"));
    CHECK(doc_is(&d, BAND "\\document(decorations:[rule, band])\n" PAGE_WITH(
                         " decorations: rule") "{\n  " RECT("b") "\n  \\frame(folio-2,x:1in,"
                                                                 "y:8in,width:2in,height:1in){"
                                                                 "Page \\page-number}\n}\n"));
    doc_close(&d);
    /* A copy cannot carry a use's inputs or body, nor an artwork's own story; a generated page
     * has no source. */
    CHECK(doc_open(&d, "\\artwork(tag,inputs:(size:1in)){\n  \\rectangle(x:0in,y:0in,width:size,"
                       "height:1in)\n}\n" PAGE_WITH("decorations:[tag]") "\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "tag"},
                  LITRYN_PUBLISHING_TREE_NOT_COPYABLE));
    doc_close(&d);
    /* A declared command may read what only repeated text has (`doc.page_number()`). */
    CHECK(doc_open(&d, "\\command(folio){ return doc.page_number() }\n\\artwork(tag){\n  "
                       "\\frame(f,x:0in,y:0in,width:1in,height:1in){\\folio}\n}\n" PAGE_WITH(
                           "decorations:[tag]") "\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "tag"},
                  LITRYN_PUBLISHING_TREE_NOT_COPYABLE));
    doc_close(&d);
    CHECK(doc_open(&d, "\\artwork(band){" RECT("shared") "}\n"
                                                         "\\paginate(f,decorations:[band]){x}\n"));
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "@f/1", .name = "band"},
                  LITRYN_PUBLISHING_TREE_DERIVED));
    doc_close(&d);
    /* With document layers, each layer's part goes before the page's own content of that layer:
     * the order the decoration painted in. */
#define LAYERED_BAND \
    "\\artwork(band){\n  \\group(layer:back){" RECT("bb") "}\n  " RECT( \
        "bt") "\n  " \
              "\\group(layer:front){" RECT("bf") "}\n}\n"
#define LAYERED_PAGE \
    "{\n  \\group(layer:back){" RECT("pb") "}\n  " RECT("pt") "\n  " \
                                                              "\\group(layer:front){" RECT( \
                                                                  "pf") "}\n}\n"
    static const char layered[] =
        "\\document(layers:[back,text,front],default-layer:text)\n" LAYERED_BAND PAGE_WITH(
            "decorations:[band]") LAYERED_PAGE;
#undef LAYERED_BAND
#undef LAYERED_PAGE
    CHECK(doc_open(&d, layered));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(drawn(&d, 0, "[band/back] pb [band/text] pt [band/front] pf"));
    CHECK(accepted(&d,
                   (action){.kind = LITRYN_PUBLISHING_TREE_DETACH, .target = "p", .name = "band"}));
    CHECK(drawn(&d, 0, "bb pb bt pt bf pf"));
    doc_close(&d);
#undef BAND
    return true;
}

/* A master page applied (LANGUAGE §4, the GUI's): the master's content copied after the
 * target's own, ids made unique, a story's frame continuing the story, and the master's own
 * decorations the target's. */
static bool master_page_copies_into_a_page(void)
{
#define MASTER \
    "\\artwork(band){" RECT("b") "}\n\\page(m,width:8in,height:9in,decorations:[band]){\n  " RECT( \
        "mr") "\n  \\frame(note,x:1in,y:1in,width:2in,height:1in){Own}\n  " \
              "\\frame(flow,x:1in,y:3in,width:2in,height:4in)\n}\n"
#define STORY "\\story(s,through:[flow]){Text}\n"
    doc d;
    CHECK(
        doc_open(&d, MASTER PAGE "{\n  " RECT("q") "\n}\n\\page(e,width:8in,height:9in)\n" STORY));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_COPY, .ids = {"m"}, .target = "m"},
                  LITRYN_PUBLISHING_TREE_DUPLICATE));
    CHECK(refused(&d,
                  (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_COPY, .ids = {"m"}, .target = "z"},
                  LITRYN_PUBLISHING_TREE_UNKNOWN));
    CHECK(accepted(
        &d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_COPY, .ids = {"m"}, .target = "p"}));
    CHECK(doc_is(&d, MASTER PAGE_WITH(" decorations: [band]") "{\n  " RECT("q") "\n  " RECT(
                         "mr") "\n  \\frame(note-2,x:1in,y:1in,width:2in,height:1in){Own}\n  "
                               "\\frame(flow-2,x:1in,y:3in,width:2in,height:4in)\n}\n"
                               "\\page(e,width:8in,height:9in)\n\\story(s,through:[flow,flow-2]){"
                               "Text}\n"));
    CHECK(drawn(&d, 1, "[band] q mr note-2 flow-2"));
    /* Again, into a page with no body: new names, and braces. */
    CHECK(accepted(
        &d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_COPY, .ids = {"m"}, .target = "e"}));
    char *text = doc_text(&d);
    CHECK(text && strstr(text, "\\page(e,width:8in,height:9in, decorations: [band]){\n  ") &&
          strstr(text, "note-3") && strstr(text, "through:[flow,flow-2,flow-3]"));
    free(text);
    CHECK(drawn(&d, 2, "[band] mr note-3 flow-3"));
    doc_close(&d);
#undef MASTER
#undef STORY
    return true;
}

/* Delete Page: a designed page's whole declaration with all it holds, one plan; a frame on it
 * leaves its story's `through:` list, the story's text running on through its other frames. A
 * paginate's page is its text's; one of a spread's only two pages is refused. */
static bool deleting_a_page_takes_what_it_holds(void)
{
#define FRAME(id) "\\frame(" id ",x:1in,y:1in,width:1in,height:1in)"
#define ONE "\\page(one,width:4in,height:4in){\n  " FRAME("a") "\n}\n"
    doc d;
    CHECK(doc_open(&d,
                   "\\story(s,through:[a,b,c]){Kept text}\n" ONE
                   "\\page(two,width:4in,height:4in){\n  " FRAME("b") "\n  \\group{\n    " FRAME(
                       "c") "\n  }\n}\n"
                            "\\page(three,width:4in,height:4in)\n"
                            "\\paginate(f,width:4in,height:4in){Flow}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 4);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "zz"},
                  LITRYN_PUBLISHING_TREE_UNKNOWN));
    CHECK(litryn_publishing_page_definition_at(d.view.order, 3)->sequence != SIZE_MAX);
    char generated[KEY];
    CHECK(strlen(litryn_publishing_page_at(d.view.order, 3).id) < sizeof(generated));
    memcpy(generated, litryn_publishing_page_at(d.view.order, 3).id,
           strlen(litryn_publishing_page_at(d.view.order, 3).id) + 1);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = generated},
                  LITRYN_PUBLISHING_TREE_DERIVED));
    const action remove = {.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "two"};
    CHECK(action_allocation_failures(&d, remove));
    CHECK(accepted(&d, remove));
    CHECK(doc_is(&d, "\\story(s,through:a){Kept text}\n" ONE "\\page(three,width:4in,height:4in)\n"
                     "\\paginate(f,width:4in,height:4in){Flow}\n"));
    /* A page with no body; then the last frame's page: the story stays, unplaced. */
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "three"}));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "one"}));
    CHECK(doc_is(&d, "\\story(s,through:[]){Kept text}\n"
                     "\\paginate(f,width:4in,height:4in){Flow}\n"));
    CHECK(d.view.page_count == 1 && d.view.stories[0].first_frame == SIZE_MAX);
    doc_close(&d);
    /* A page written in a paginate's text goes from the text. */
    CHECK(doc_open(&d, "\\paginate(f,width:4in,height:4in){Before\n\n"
                       "\\page(inset,width:4in,height:4in)\n\nAfter}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "inset"}));
    CHECK(doc_is(&d, "\\paginate(f,width:4in,height:4in){Before\n\nAfter}\n"));
    doc_close(&d);
    /* A spread keeps two pages or more. */
    CHECK(doc_open(&d, "\\spread{\n\\page(l,width:4in,height:4in)\n\\page(m,width:4in,height:4in)\n"
                       "\\page(r,width:4in,height:4in)\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.page_count == 3);
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "m"}));
    CHECK(doc_is(&d,
                 "\\spread{\n\\page(l,width:4in,height:4in)\n\\page(r,width:4in,height:4in)\n}\n"));
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_PAGE_DELETE, .target = "r"},
                  LITRYN_PUBLISHING_TREE_SPREAD));
    doc_close(&d);
#undef ONE
#undef FRAME
    return true;
}

/* A shape written in text is edited in its text: identically spelled ones share one artwork, so
 * its row's `#N` names no one site and every tree action through it refuses as unknown. */
static bool shapes_in_text_are_edited_in_text(void)
{
    doc d;
    CHECK(doc_open(&d, "\\paginate(t){A \\rectangle(width:1in,height:1in,fill:black) and "
                       "\\rectangle(width:1in,height:1in,fill:black) B.}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    char key[24] = {0};
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        if (d.view.nodes[i].kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            snprintf(key, sizeof(key), "#%zu", i);
        }
    }
    CHECK(key[0]);
    static const litryn_publishing_tree_action_kind kinds[] = {
        LITRYN_PUBLISHING_TREE_DELETE, LITRYN_PUBLISHING_TREE_TRANSLATE,
        LITRYN_PUBLISHING_TREE_GROUP, LITRYN_PUBLISHING_TREE_FRONT};
    for (size_t k = 0; k < sizeof(kinds) / sizeof(*kinds); ++k)
    {
        CHECK(refused(&d,
                      (action){.kind = kinds[k],
                               .ids = {key},
                               .dx = {.absolute = {.numerator = 1, .denominator = 1}}},
                      LITRYN_PUBLISHING_TREE_UNKNOWN));
    }
    doc_close(&d);
    return true;
}

/* The mask tool (LANGUAGE §10): a group takes the mask, a leaf its group's when that group holds
 * it alone, else a new group around it; clear takes it away again. */
static bool mask_tool_masks_through_a_group(void)
{
    doc d;
    CHECK(
        doc_open(&d, "\\artwork(fade){" RECT("f") "}\n" PAGE "{\n  " RECT("a") "\n  \\group{" RECT(
                         "b") "}\n  \\group{" RECT("c") RECT("d") "}\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"a"}, .name = "none"},
                  LITRYN_PUBLISHING_TREE_UNKNOWN));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"a"}, .name = "fade"}));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"b"}, .name = "fade"}));
    CHECK(
        accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"c"}, .name = "fade"}));
    CHECK(doc_is(&d,
                 "\\artwork(fade){" RECT("f") "}\n" PAGE "{\n  \\group(mask: fade){\n    " RECT(
                     "a") "\n  }\n"
                          "  \\group(mask: fade){" RECT("b") "}\n"
                                                             "  \\group{\\group(mask: fade){" RECT(
                                                                 "c") "}" RECT("d") "}\n}\n"));
    CHECK(drawn(&d, 0, "a b c d"));
    action clear = {.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"a"}};
    names ids;
    litryn_publishing_tree_request q = request_of(&clear, &ids);
    labelled(&d, &q, &ids);
    q.clear = true;
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_STALE;
    CHECK(litryn_publishing_tree_action(litryn_allocator_system(), d.report.result, d.source, ID,
                                        d.revision, &q, &plan, &refusal) == LITRYN_OK);
    CHECK(litryn_source_apply(d.source, d.revision, plan.edits.data, plan.edits.length) ==
          LITRYN_OK);
    litryn_publishing_arrange_plan_destroy(&plan);
    CHECK(doc_build(&d));
    char *text = doc_text(&d);
    CHECK(text && !strstr(text, "\\group(mask: fade){\n"));
    free(text);
    doc_close(&d);
    /* A leaf's own `layer:` would be nested by a new group. */
    CHECK(doc_open(&d, "\\document(layers:[back,text],default-layer:text)\n\\artwork(fade){" RECT(
                           "f") "}\n" PAGE "{\n  \\rectangle(-- [a]\nlayer:back,x:1in,y:1in,"
                                "width:1in,height:1in)\n}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(refused(&d, (action){.kind = LITRYN_PUBLISHING_TREE_MASK, .ids = {"a"}, .name = "fade"},
                  LITRYN_PUBLISHING_TREE_LAYERED));
    doc_close(&d);
    return true;
}

/* Depth is bounded; tree size and rows of repeated objects are only accounted. */
static bool tree_size_has_no_ceiling(void)
{
    /* 1,500 rows on one page: past the former 1,024-node tree ceiling, admitted and editable
     * (DEVELOPMENT "No artificial limits"). */
    size_t capacity = 1500 * 110 + 64;
    char *text = malloc(capacity);
    CHECK(text);
    size_t used = (size_t)snprintf(text, capacity, PAGE "{\n");
    for (int i = 0; i < 1500; ++i)
    {
        used += (size_t)snprintf(text + used, capacity - used,
                                 "\\rectangle(-- [g%d]\nx:1in,y:1in,width:1in,height:1in,"
                                 "fill:(r:1,g:2,b:3))\n",
                                 i);
    }
    snprintf(text + used, capacity - used, "}\n");
    doc d = {0};
    CHECK(doc_open(&d, text));
    free(text);
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.graphic_count == 1500);
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_DELETE, .ids = {"g1499"}}));
    CHECK(d.view.graphic_count == 1499);
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_GROUP, .ids = {"g1200", "g1201"}}));
    CHECK(accepted(&d, (action){.kind = LITRYN_PUBLISHING_TREE_FRONT, .ids = {group_key(&d, 0)}}));
    doc_close(&d);
    /* Hashed names find what the scan found: a frame's name repeated past the first sixteen rows
     * refuses as a duplicate located at the later declaration. */
    {
        char many[8192];
        size_t at = (size_t)snprintf(many, sizeof(many), PAGE "{\n");
        for (int i = 0; i < 30; ++i)
        {
            at += (size_t)snprintf(many + at, sizeof(many) - at,
                                   "\\frame(f%d,x:1in,y:1in,width:1in,height:1in){x}\n", i);
        }
        const char later[] = "\\frame(f21,x:2in";
        at += (size_t)snprintf(many + at, sizeof(many) - at,
                               "%s,y:1in,width:1in,height:1in){x}\n}\n", later);
        CHECK(doc_open(&d, many));
        const char *spot = strstr(many, later);
        CHECK(d.report.outcome == LITRYN_PUBLISHING_DUPLICATE && spot &&
              d.report.origin.start >= (size_t)(spot - many) &&
              d.report.origin.start < (size_t)(spot - many) + strlen(later));
        doc_close(&d);
    }
    /* A paginate's first capacity is its occurrences and a quarter more, at least sixteen,
     * whatever it repeats: sizing doubles it while its text is overset. */
    CHECK(doc_open(
        &d, "\\artwork(band){" RECT("a") "\n" RECT("b") "}\n"
                                                        "\\paginate(f,decorations:[band]){x}\n"));
    CHECK(litryn_publishing_sequence_capacity(&d.view, 0) == d.view.sequences[0].occurrences + 16);
    doc_close(&d);
    return true;
}

int main(void)
{
    const bool pass =
        sibling_order_is_paint_order() && word_names() &&
        groups_are_contiguous_and_empty_ones_paint_nothing() && object_placement_diagnoses() &&
        generated_page_paints_decorations_then_text() &&
        renames_and_reading_order_do_not_restack() && document_defaults() && area_boxes() &&
        document_layers() && many_document_layers() && binding_sides() && break_pages() &&
        spread_in_text() && optional_ids() && spreads() && page_numbers() && shape_outlines() &&
        color_values() && spot_inks_listed() && print_colours() &&
        rename_updates_references_or_refuses() && group_and_ungroup_preserve_order_and_bytes() &&
        moves_keep_wrapped_declarations_exact() && invalid_grouping_refuses_atomically() &&
        reparent_and_arrange_have_stated_positions() && translate_moves_each_object_once() &&
        copy_keeps_every_option() && translate_writes_unstated_positions() &&
        delete_repairs_links_and_keeps_text() && membership_is_not_page_order() &&
        new_objects_enter_the_body_last() && detach_paints_where_the_decoration_did() &&
        master_page_copies_into_a_page() && deleting_a_page_takes_what_it_holds() &&
        mask_tool_masks_through_a_group() && shapes_in_text_are_edited_in_text() &&
        tree_size_has_no_ceiling();
    return pass ? 0 : 1;
}
