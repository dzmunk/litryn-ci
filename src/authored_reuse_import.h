#ifndef LITRYN_AUTHORED_REUSE_IMPORT_H
#define LITRYN_AUTHORED_REUSE_IMPORT_H

#include "authored_reuse_private.h"

/* A result an import reads, and what the nodes of one, a lowering, take over from the last
 * result. */
typedef struct reuse_import_source
{
    const litryn_authored_result *result;
    const litryn_authored_taken *taken;
    size_t taken_count;
} reuse_import_source;

/* A node an import stores, in document order: what it holds follows it, its children first and
 * then its entries, each with all it holds. */
typedef struct reuse_import_node
{
    litryn_authored_handle handle;
    size_t moved;      /* How far the edit moves it, modular; of a lowering's node none. */
    litryn_u32 source; /* The result it is read from (litryn_reuse_import_source). */
    litryn_u32 parent; /* Its own place for an item's first. */
    litryn_u32 end;    /* Past the last node in it. */
    litryn_u32 children;
    litryn_u32 own; /* The nodes in it, itself too, outside the bodies in it. */
    litryn_u32 item;
    litryn_u32 body; /* The body holding its children; 0 for none. */
    litryn_u32 name; /* Its name's slot in its page; LITRYN_AUTHORED_INDEX_NONE for none. */
    /* litryn_authored_node_info's; of one round the edit what it says for itself alone, until
     * litryn_reuse_import_state adds what the nodes in it give it. */
    litryn_u32 flags;
    bool holds; /* A node whose children a body may hold (may_hold_body), and no other node. */
    bool entry; /* An entry of its parent, no child. */
    bool kept;  /* One of the last result, made again where it stands after the edit. */
    bool round; /* A kept one the edit lies in. */
} reuse_import_node;

/* An item the nodes from `node` on make, over bytes of the source after the edit. */
typedef struct reuse_import_item
{
    size_t node;
    size_t base, extent;
    litryn_u32 group; /* 0 until litryn_reuse_import_finish gives a new item its own. */
} reuse_import_item;

/* Items [first, first + count) of body `body` of the last result that node `node` takes over:
 * before child `at` of those made for it, and over bytes [start, end) after the edit. */
typedef struct reuse_import_run
{
    size_t node;
    size_t at;
    litryn_u32 body;
    size_t first, count;
    size_t start, end;
    size_t made; /* The body made whose largest run it is; SIZE_MAX for none. */
} reuse_import_run;

/* A body made from the children of `node`: items [first, first + count), and round them the
 * import's runs [run, run + runs). It is the last result's body `id` going on with the largest run,
 * where that one is the largest that such a body has of it, and else a new one, `body`. */
typedef struct reuse_import_body
{
    size_t node;
    size_t first, count;
    size_t run, runs;
    litryn_u32 id;
    reuse_body *body;
} reuse_import_body;

/* Children [first, first + count) of the Content node an edit lies in replaced by children
 * [made_first, made_first + made) of a lowering's; `before` is what the spans before it grow by. */
typedef struct reuse_opened_span
{
    size_t first, count, made_first, made, before;
    litryn_u32 source;
    litryn_authored_handle content;
} reuse_opened_span;

/* Where an edit lies in the last result: between the delimiters of a Content node over old bytes
 * [start, end). `spans` replace children the node holds itself; children in a body are replaced
 * there (litryn_reuse_store_splice), with no spans here. Growth is modular. */
typedef struct reuse_opening
{
    litryn_u32 source; /* That result's number in the import. */
    litryn_authored_handle content;
    size_t start, end;
    size_t growth;
    const reuse_opened_span *spans;
    size_t span_count;
} reuse_opening;

/* What one edit or initialization stores, read from canonical lowerings and, for what stands
 * round an edit, from the last result: first every item is read (lowered, again), then finish
 * decides the bodies and writes owned pages, and store gives a staged result all of them. No
 * pointer into a result outlives the import. init makes an empty owning import; destroy releases
 * its pages and bodies at any point, also after a failure. */
typedef struct reuse_import
{
    reuse_domain *domain;
    const litryn_authored_result *last; /* What an edit is made to; NULL for a first result. */
    const reuse_opening *opening;
    litryn_vector sources; /* reuse_import_source */
    litryn_vector nodes;   /* reuse_import_node */
    litryn_vector items;   /* reuse_import_item */
    litryn_vector runs;    /* reuse_import_run, by node, and of each in order. */
    litryn_vector taken;   /* reuse_taken: the same by body, and of each in order, once finished. */
    litryn_vector bodies;  /* reuse_import_body */
    litryn_vector pages;   /* reuse_page * */
    litryn_u32 first_page;
    litryn_u32 number; /* Of the domain's imports: what its lowered nodes are made by. */
} reuse_import;

typedef struct reuse_root_shape
{
    litryn_authored_handle document;
    litryn_authored_handle content;
} reuse_root_shape;

static inline const reuse_import_node *import_node(const reuse_import *import, size_t at)
{
    return (const reuse_import_node *)import->nodes.data + at;
}

static inline const reuse_import_item *import_item(const reuse_import *import, size_t index)
{
    return (const reuse_import_item *)import->items.data + index;
}

/* The refs of node `at` and of its name (REUSE_REF_NONE: it has none), once finished. */
static inline reuse_ref import_ref(const reuse_import *import, size_t at)
{
    return make_ref(import->first_page + (litryn_u32)(at / REUSE_PAGE_NODE_CAPACITY),
                    (litryn_u32)(at % REUSE_PAGE_NODE_CAPACITY));
}

static inline reuse_ref import_name(const reuse_import *import, size_t at)
{
    const litryn_u32 name = import_node(import, at)->name;
    return name == LITRYN_AUTHORED_INDEX_NONE ? REUSE_REF_NONE
                                              : make_ref(ref_page(import_ref(import, at)), name);
}

/* What node `at` takes over: *count runs, NULL for none. */
const reuse_import_run *litryn_reuse_import_runs(const reuse_import *import, size_t at,
                                                 size_t *count);

litryn_result litryn_reuse_import_init(reuse_import *import, reuse_domain *domain,
                                       const litryn_authored_result *last);
void litryn_reuse_import_destroy(reuse_import *import);
/* A result the import reads, alive until finish, with what it takes over from the last one. */
litryn_result litryn_reuse_import_source(reuse_import *import, reuse_import_source source,
                                         litryn_u32 *out);
/* Children [first, first + count) of a lowering's Content node, each an item of its own. */
litryn_result litryn_reuse_import_lowered(reuse_import *import, litryn_u32 number,
                                          litryn_authored_handle content, size_t first,
                                          size_t count);
/* The item of `root` made again round the edit, in its group and from its place: the nodes the
 * edit lies in grow, those after it move, and `opening`'s spans take their children's places. */
litryn_result litryn_reuse_import_again(reuse_import *import, const reuse_opening *opening,
                                        litryn_authored_handle root, litryn_u32 group, size_t base,
                                        size_t extent);
/* The flags of the nodes the edit lies in, those of the item read last, as what stands in them
 * now gives them, from the innermost out; `held` is what the items of that one's body give it, 0
 * where it has none. The result: what the item gives the node whose body it stands in. */
litryn_u32 litryn_reuse_import_state(reuse_import *import, litryn_u32 held);
/* Which children stand in bodies, and the pages and bodies of all of it. */
litryn_result litryn_reuse_import_finish(reuse_import *import,
                                         litryn_authored_reuse_measurement *measurement);
/* Item `index` as a sequence holds it after byte `from`; its order key is not yet given. */
litryn_result litryn_reuse_import_rope_item(const reuse_import *import, size_t index, size_t from,
                                            reuse_rope_item *out);
/* The pages and bodies given to a staged result, and each body of the last result inside an item
 * made again put where it stands now. */
litryn_result litryn_reuse_import_store(const reuse_import *import,
                                        litryn_authored_reuse_result *reuse,
                                        litryn_authored_reuse_measurement *measurement);

litryn_result litryn_reuse_import_root_shape(const litryn_authored_result *source,
                                             reuse_root_shape *out);
/* `count` numbers from a counter of the domain, the first of them. */
litryn_result litryn_reuse_import_take_id(litryn_u32 *counter, size_t count, litryn_u32 *out);
/* The page of the document and its Content over the items of a staged result, or of its book's runs
 * where it is a view, with the \document declarations among those. */
litryn_result litryn_reuse_import_create_header_page(
    const reuse_import *import, const litryn_authored_reuse_result *reuse, reuse_page **out_page,
    reuse_ref *out_content, reuse_ref *out_document,
    litryn_authored_reuse_measurement *measurement);

#endif
