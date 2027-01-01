#ifndef LITRYN_AUTHORED_REUSE_PRIVATE_H
#define LITRYN_AUTHORED_REUSE_PRIVATE_H

#include "authored_internal.h"
#include <stdalign.h>
#include <stdint.h>

/* Mutable layouts belong exclusively to the reusable-storage implementation.
 * Published records are immutable. A staged result owns its roots; retained
 * roots/pages keep old snapshots alive. No reader outside this subsystem may
 * include this header. */
#define REUSE_PAGE_NODE_CAPACITY LITRYN_AUTHORED_REUSE_PAGE_NODE_CAPACITY
#define REUSE_PV_FANOUT 32u
#define REUSE_PV_SHIFT 5u
#define REUSE_ROPE_LEAF_CAPACITY 32u
#define REUSE_ROPE_CURSOR_CAPACITY 64u
#define REUSE_DEFAULT_ORDER_STRIDE (UINT64_C(1) << 32)
#define REUSE_REF_NONE UINT64_MAX
/* children.start of a Content or Paragraph node whose children are the items of a body
 * (reuse_body), its number in children.count. The document's own Content is body 0. */
#define REUSE_BODY_CHILDREN SIZE_MAX

typedef litryn_u64 reuse_ref;

typedef struct reuse_domain reuse_domain;
typedef struct reuse_view reuse_view;
typedef struct reuse_pv_node reuse_pv_node;
typedef struct reuse_rope reuse_rope;
typedef struct reuse_body reuse_body;
typedef struct reuse_book reuse_book;

/* What a map's values are: plain numbers, or references it holds, of page views or bodies. */
typedef enum reuse_pv_kind
{
    REUSE_PV_VALUES = 0,
    REUSE_PV_CATALOG,
    REUSE_PV_BODIES
} reuse_pv_kind;

typedef struct reuse_pv
{
    reuse_pv_node *root;
    size_t count;
    unsigned depth;
    reuse_pv_kind kind;
} reuse_pv;

typedef struct reuse_origin
{
    litryn_u32 group;
    size_t relative_start;
    size_t length;
    litryn_authored_origin_role role;
    litryn_u32 occurrence;
} reuse_origin;

typedef struct reuse_issue
{
    litryn_authored_issue_domain domain;
    litryn_u32 code;
    litryn_u32 origin;
} reuse_issue;

typedef struct reuse_fragment
{
    litryn_u32 primary_origin;
    litryn_u32 secondary_origin;
    litryn_u32 value;
    litryn_u32 kind;
} reuse_fragment;

typedef struct reuse_name
{
    litryn_authored_range segments;
} reuse_name;

typedef struct reuse_name_segment
{
    litryn_u32 origin;
} reuse_name_segment;

typedef struct reuse_entry
{
    litryn_authored_entry_kind kind;
    reuse_ref target;
} reuse_entry;

typedef struct reuse_reference
{
    litryn_authored_reference_kind kind;
    reuse_ref target;
} reuse_reference;

typedef union reuse_payload
{
    litryn_authored_configuration_info configuration;

    struct
    {
        litryn_u32 fragments_start;
        litryn_u32 fragments_count;
    } fragments;

    struct
    {
        litryn_u32 name;
        litryn_authored_core_form core_form;
    } construct;

    struct
    {
        litryn_u32 name;
    } named;

    struct
    {
        litryn_authored_number_info info;
    } number;

    struct
    {
        litryn_u32 value;
    } scalar;

    struct
    {
        litryn_authored_operator operator_kind;
    } expression;

    struct
    {
        litryn_authored_missing_kind kind;
        bool has_expected_byte;
        unsigned char expected_byte;
    } missing;

    struct
    {
        litryn_authored_invalid_kind kind;
    } invalid;

    struct
    {
        bool complete;
    } lua;
} reuse_payload;

typedef struct reuse_node
{
    litryn_authored_kind kind;
    litryn_u32 flags;
    litryn_authored_payload_family payload_family;
    /* The last import (reuse_domain.next_import) that changed what the node says, itself but not
     * what it holds: a node has a handle and this for as long as it is one node, however often it
     * is stored again. */
    litryn_u32 made;
    litryn_authored_range children;
    litryn_authored_range entries;
    litryn_authored_range references;
    litryn_authored_range origins;
    litryn_authored_range issues;
    reuse_payload payload;
} reuse_node;

typedef struct reuse_page
{
    reuse_domain *domain;
    size_t allocation_size;
    size_t reference_count;
    litryn_u32 id;
    litryn_u32 node_count;
    litryn_u32 name_count;
    litryn_u32 child_count;
    litryn_u32 entry_count;
    litryn_u32 reference_count_records;
    litryn_u32 origin_count;
    litryn_u32 issue_count;
    litryn_u32 fragment_count;
    litryn_u32 name_segment_count;
    size_t nodes_offset;
    size_t names_offset;
    size_t children_offset;
    size_t entries_offset;
    size_t references_offset;
    size_t origins_offset;
    size_t issues_offset;
    size_t fragments_offset;
    size_t name_segments_offset;
    max_align_t alignment;
    unsigned char data[];
} reuse_page;

struct reuse_view
{
    reuse_domain *domain;
    size_t reference_count;
    reuse_page *page;
    litryn_u64 occupied_nodes[2];
    litryn_u64 occupied_names[2];
    litryn_u32 reverse_nodes[REUSE_PAGE_NODE_CAPACITY];
    litryn_u32 reverse_names[REUSE_PAGE_NODE_CAPACITY];
};

struct reuse_pv_node
{
    reuse_domain *domain;
    size_t reference_count;
    bool leaf;

    union
    {
        litryn_u64 values[REUSE_PV_FANOUT];
        reuse_pv_node *children[REUSE_PV_FANOUT];
    } as;
};

/* Of an item, for its sequence alone, beside the flags it gives above: it is a \document. Those of
 * the document's own Content are its declarations (litryn_authored_configuration_info). */
#define REUSE_ITEM_DOCUMENT (UINT32_C(1) << 31)

/* A child of a body, with all it holds but what stands in the bodies inside it: the nodes of an
 * item have one origin group, relative to the item's start. */
typedef struct reuse_rope_item
{
    reuse_ref child;
    litryn_u64 order_key;
    size_t gap_before;
    size_t extent;
    size_t before; /* The width before it in its leaf, which the leaf states: a lookup reads it. */
    litryn_u32 group;
    litryn_u32 above; /* What it gives the node that holds it (litryn_authored_flags_above), and
                       * REUSE_ITEM_DOCUMENT. */
} reuse_rope_item;

struct reuse_rope
{
    reuse_domain *domain;
    size_t reference_count;
    size_t item_count;
    size_t node_count;
    size_t source_width;
    litryn_u64 first_key;
    litryn_u64 last_key;
    unsigned height;
    litryn_u32 above; /* Its items' together. */
    bool leaf;
    reuse_rope *left; /* A branch's sides. */
    reuse_rope *right;
    reuse_rope_item items[]; /* A leaf's, item_count of them. */
};

/* The children of a Content or Paragraph node as a sequence, so that an edit among them makes the
 * changed ones again and shares the rest. A body stands inside the item its node belongs to, and
 * that item in another body, up to the document's own (litryn_authored_reuse_result.root_children)
 * or another file's (reuse_book). */
struct reuse_body
{
    reuse_domain *domain;
    size_t reference_count;
    reuse_rope *items;
    reuse_ref holder; /* The node whose children they are. */
    litryn_u32 group; /* The origin group of the item that node belongs to; 0 for a file's. */
    litryn_u32 entry; /* Of a file's items its source entry. */
    size_t start;     /* Where the items start, from that item's start. */
};

/* Another file of the book an edited file is in: its root children, or some of them, are the items
 * of a body. */
typedef struct reuse_book_file
{
    litryn_authored_source_entry source;
    const litryn_source *text; /* What a view's origins in it stand in, borrowed. */
    litryn_u32 body;
    bool some;     /* Not all of its root children. */
    size_t issues; /* Its nodes'. */
    litryn_u32
        first_page; /* Its nodes are in these pages, which hold no other than files' of a book. */
    size_t page_count;
} reuse_book_file;

/* Items [first, first + count) of body `body`: children `at` on of a view's root Content. */
typedef struct reuse_run
{
    litryn_u32 body;
    size_t first, count, at;
} reuse_run;

/* The other files of a book, source entry k + 1 of which is files[k]. The edited file's own result
 * carries them from edit to edit and says nothing of them; a view of it states with `runs` the
 * book: the root children of all its files in reading order. Never changed once a result has it. */
struct reuse_book
{
    reuse_domain *domain;
    size_t reference_count;
    size_t bytes;
    size_t file_count;
    size_t run_count; /* 0 in the edited file's own result. */
    size_t children;  /* Of the view's root Content. */
    litryn_u32 main_entry;
    bool detached;   /* The edited file is none of the book's: the view holds nothing of it. */
    reuse_run *runs; /* Behind the files. The edited file's last one is there though empty. */
    reuse_book_file files[];
};

/* Items [first, first + count) of body `body` of the last result, whose Content node an edit takes
 * away, that go on in a body it makes: that one itself where `stays`, else another. */
typedef struct reuse_taken
{
    litryn_u32 body;
    bool stays;
    size_t first, count;
    size_t run; /* Which of the import's it is (reuse_import_run). */
} reuse_taken;

typedef struct reuse_rope_cursor
{
    const reuse_rope *pending[REUSE_ROPE_CURSOR_CAPACITY];
    size_t pending_count;
    const reuse_rope *leaf;
    litryn_u32 leaf_index;
} reuse_rope_cursor;

struct reuse_domain
{
    litryn_allocator allocator;
    size_t reference_count;
    litryn_u32 next_page_id;
    litryn_u32 next_group_id;
    litryn_u32 next_body_id;
    litryn_u32 next_import;
    litryn_u32 next_numbering;
    litryn_u64 order_stride;
    size_t live_bytes;
    size_t peak_bytes;
    size_t allocation_calls;
    size_t retain_calls;
    size_t ownership_release_calls;
    size_t deallocation_calls;
    size_t pages_reclaimed;
    size_t fail_retain_countdown;
    bool operation_active;
    size_t operation_peak_live;
};

struct litryn_authored_reuse_result
{
    reuse_domain *domain;
    litryn_authored_source_entry source;
    /* Node handles are below node_count; node_holes of them name no node (forward entry 0): an
     * edit leaves a removed node's handle a hole, and compaction renumbers them away. */
    size_t node_count;
    size_t node_holes;
    size_t name_count;
    size_t issue_count; /* Its nodes' issues, all told. */
    /* Two results of a domain with one numbering name a node they both hold by one handle: a
     * compaction begins another. */
    litryn_u32 numbering;
    litryn_authored_handle root;
    litryn_authored_handle content;

    reuse_ref root_ref;
    reuse_ref content_ref;
    reuse_pv forward_nodes;
    reuse_pv forward_names;
    reuse_pv catalog;
    /* Per origin group the order key of its item, and the body the item stands in. */
    reuse_pv locators;
    reuse_pv parents;
    reuse_pv bodies;
    reuse_rope *root_children; /* Body 0's items; NULL for none. */
    size_t tail_gap;
    size_t live_pages;
    size_t catalog_node_capacity;
    size_t catalog_name_capacity;
    reuse_book *book; /* NULL: no other file. */
};

/* Checked arithmetic and allocation accounting are small shared primitives.
 * Keeping these inline preserves their use inside sequence/map allocation loops;
 * no allocator wrapper or independent ownership object is introduced. */
static inline bool add_size(size_t left, size_t right, size_t *out)
{
    if (left > SIZE_MAX - right)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static inline bool multiply_size(size_t left, size_t right, size_t *out)
{
    if (left != 0 && right > SIZE_MAX / left)
    {
        return false;
    }
    *out = left * right;
    return true;
}

static inline void metric_add(size_t *value, size_t amount)
{
    *value = *value > SIZE_MAX - amount ? SIZE_MAX : *value + amount;
}

static inline litryn_result reuse_allocate(reuse_domain *domain, size_t size, void **out)
{
    litryn_result status;
    if (domain == NULL || out == NULL || size == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_allocate(domain->allocator, size, alignof(max_align_t), out);
    if (status == LITRYN_OK)
    {
        ++domain->allocation_calls;
        domain->live_bytes += size;
        if (domain->live_bytes > domain->peak_bytes)
        {
            domain->peak_bytes = domain->live_bytes;
        }
        if (domain->operation_active && domain->live_bytes > domain->operation_peak_live)
        {
            domain->operation_peak_live = domain->live_bytes;
        }
    }
    return status;
}

static inline void reuse_deallocate(reuse_domain *domain, void *memory, size_t size)
{
    if (domain == NULL || memory == NULL)
    {
        return;
    }
    ++domain->deallocation_calls;
    domain->live_bytes -= size;
    litryn_deallocate(domain->allocator, memory, size, alignof(max_align_t));
}

static inline bool retain_permitted(reuse_domain *domain)
{
    if (domain->fail_retain_countdown == 0)
    {
        return true;
    }
    if (domain->fail_retain_countdown == 1)
    {
        domain->fail_retain_countdown = 0;
        return false;
    }
    --domain->fail_retain_countdown;
    return true;
}

/* Packed page access and persistent lookup are used by every hot query. These
 * read primitives stay inline; map/path mutation remains in the store module. */
static inline reuse_ref make_ref(litryn_u32 page, litryn_u32 slot)
{
    return ((litryn_u64)page << 32) | slot;
}

static inline litryn_u32 ref_page(reuse_ref ref)
{
    return (litryn_u32)(ref >> 32);
}

static inline litryn_u32 ref_slot(reuse_ref ref)
{
    return (litryn_u32)ref;
}

static inline size_t pv_capacity(unsigned depth)
{
    size_t capacity = REUSE_PV_FANOUT;
    while (depth-- != 0)
    {
        if (capacity > SIZE_MAX / REUSE_PV_FANOUT)
        {
            return SIZE_MAX;
        }
        capacity *= REUSE_PV_FANOUT;
    }
    return capacity;
}

/* Slot of a level by shifts: the fanout is 2^REUSE_PV_SHIFT, an index is below the capacity of
 * the vector's depth, and a depth never exceeds 12 (pv_capacity saturates there), so every
 * shift is below 64. */
static inline litryn_u64 pv_get(const reuse_pv *vector, size_t index)
{
    _Static_assert(REUSE_PV_FANOUT == 1u << REUSE_PV_SHIFT, "fanout is the shift's power");
    if (vector == NULL || index >= vector->count || vector->root == NULL)
    {
        return 0;
    }
    const reuse_pv_node *node = vector->root;
    for (unsigned level = vector->depth; level != 0; --level)
    {
        node = node->as.children[(index >> (REUSE_PV_SHIFT * level)) & (REUSE_PV_FANOUT - 1u)];
        if (node == NULL)
        {
            return 0;
        }
    }
    return node->as.values[index & (REUSE_PV_FANOUT - 1u)];
}

static inline bool bitmap_get(const litryn_u64 bits[2], litryn_u32 slot)
{
    return slot < REUSE_PAGE_NODE_CAPACITY && (bits[slot / 64] & (UINT64_C(1) << (slot % 64))) != 0;
}

static inline reuse_view *catalog_get(const litryn_authored_reuse_result *reuse, litryn_u32 page_id)
{
    if (reuse == NULL || page_id >= reuse->catalog.count)
    {
        return NULL;
    }
    return (reuse_view *)(uintptr_t)pv_get(&reuse->catalog, page_id);
}

/* Body `id`, one inside the document's own; NULL for none. */
static inline const reuse_body *body_get(const litryn_authored_reuse_result *reuse, litryn_u32 id)
{
    return (const reuse_body *)(uintptr_t)pv_get(&reuse->bodies, id);
}

/* Whether a body may hold the children of a node of this kind, for they alone say what they do: a
 * Content node's, a paragraph's, or a mark's, which holds nothing else where no arguments follow
 * it. */
static inline bool may_hold_body(litryn_authored_kind kind)
{
    return kind == LITRYN_AUTHORED_CONTENT || kind == LITRYN_AUTHORED_PARAGRAPH ||
           litryn_authored_is_mark(kind);
}

/* The items of body `id`, NULL for none. */
static inline const reuse_rope *body_items(const litryn_authored_reuse_result *reuse, litryn_u32 id)
{
    if (id == 0)
    {
        return reuse->root_children;
    }
    const reuse_body *body = body_get(reuse, id);
    return body == NULL ? NULL : body->items;
}

/* The book `reuse` is a view of; NULL for a result of one file. */
static inline const reuse_book *viewed_book(const litryn_authored_reuse_result *reuse)
{
    return reuse->book != NULL && reuse->book->run_count != 0 ? reuse->book : NULL;
}

/* The source of entry `entry` of a result, NULL for none. */
static inline const litryn_authored_source_entry *
source_entry(const litryn_authored_reuse_result *reuse, size_t entry)
{
    return entry == 0 ? &reuse->source
           : reuse->book != NULL && entry <= reuse->book->file_count
               ? &reuse->book->files[entry - 1].source
               : NULL;
}

static inline reuse_node *page_nodes(reuse_page *page)
{
    return ((reuse_node *)(void *)((unsigned char *)page + page->nodes_offset));
}

static inline reuse_name *page_names(reuse_page *page)
{
    return ((reuse_name *)(void *)((unsigned char *)page + page->names_offset));
}

static inline reuse_ref *page_children(reuse_page *page)
{
    return ((reuse_ref *)(void *)((unsigned char *)page + page->children_offset));
}

static inline reuse_entry *page_entries(reuse_page *page)
{
    return ((reuse_entry *)(void *)((unsigned char *)page + page->entries_offset));
}

static inline reuse_reference *page_references(reuse_page *page)
{
    return ((reuse_reference *)(void *)((unsigned char *)page + page->references_offset));
}

static inline reuse_origin *page_origins(reuse_page *page)
{
    return ((reuse_origin *)(void *)((unsigned char *)page + page->origins_offset));
}

static inline reuse_issue *page_issues(reuse_page *page)
{
    return ((reuse_issue *)(void *)((unsigned char *)page + page->issues_offset));
}

static inline reuse_fragment *page_fragments(reuse_page *page)
{
    return ((reuse_fragment *)(void *)((unsigned char *)page + page->fragments_offset));
}

static inline reuse_name_segment *page_name_segments(reuse_page *page)
{
    return ((reuse_name_segment *)(void *)((unsigned char *)page + page->name_segments_offset));
}

#endif
