#ifndef LITRYN_SYNTAX_INTERNAL_H
#define LITRYN_SYNTAX_INTERNAL_H

#include "litryn/syntax.h"
#include "syntax_evidence.h"
#include "token_store.h"

/* Whether a node is a mark: a format with a kind of its own, the text in its braces its own
 * children. */
static inline bool litryn_syntax_is_mark(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_EMPHASIS || kind == LITRYN_SYNTAX_STRONG ||
           kind == LITRYN_SYNTAX_STRIKE || kind == LITRYN_SYNTAX_UNDERLINE ||
           kind == LITRYN_SYNTAX_SUPERSCRIPT || kind == LITRYN_SYNTAX_SUBSCRIPT;
}

/* Whether a node is a body, which stands between delimiters of its own: text or code, or a
 * literal's lines. */
static inline bool litryn_syntax_is_body(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_CONTENT || kind == LITRYN_SYNTAX_LITERAL;
}

/* A restart checkpoint, of a body's child or of a command in a paragraph (parser_restart.h). No
 * borrowed source pointers or absolute positions. Delimiter stack uses two bits per entry
 * (implementation depth 64). */
typedef struct litryn_syntax_checkpoint
{
    size_t indentation; /* The line's; 0 at its end, where nothing more is read by it. */
    size_t construct_indent;
    /* The distances back to the owner before it that looked ahead to here or past it, and on to
     * where that ended; 0 and 0 where none did. */
    size_t lookahead_dependency, lookahead_reach;
    litryn_u64 closers[2];
    unsigned char depth, frame_count, previous, flow;
    bool line_start, line_prefix, content_start, root, code, row, inline_text;
    bool goes_on; /* It stands in a paragraph, which goes on there. */
} litryn_syntax_checkpoint;

/* A filter for records which may carry a restart point. Different depths can share a bit.
 * The search checks the actual depth and the checkpoint at every candidate. */
static inline litryn_u64 litryn_syntax_metadata_flag(size_t depth)
{
    return (litryn_u64)1 << (depth % 64u);
}

typedef enum litryn_syntax_record_type
{
    LITRYN_SYNTAX_RECORD_NODE,
    LITRYN_SYNTAX_RECORD_DIAGNOSTIC,
    LITRYN_SYNTAX_RECORD_CHECKPOINT
} litryn_syntax_record_type;

typedef struct litryn_syntax_record
{
    litryn_syntax_record_type type;

    union
    {
        struct
        {
            size_t length, entries, nodes, children, metadata, depth;
            litryn_syntax_kind kind;
            litryn_u32 flags;

            union
            {
                litryn_syntax_expected expected; /* A MISSING node's. */
                /* A body's: the indentation of the line it closes on, which what follows
                 * on that line is read by; 0 where only closing delimiters do. UINT32_MAX stands
                 * for no one indentation. */
                litryn_u32 closing_indent;
            };

            unsigned char expected_byte;
            bool last_child, owns_bytes;
            /* A Content node's: what it ends with is wrong, so that a blank line behind it ends the
             * command it stands in. */
            bool closing_wrong;
        } node;

        struct
        {
            litryn_syntax_diagnostic_code code;
            size_t offset, length;
        } diagnostic;

        litryn_syntax_checkpoint checkpoint;
    } as;
} litryn_syntax_record;

struct litryn_syntax_tree
{
    litryn_allocator allocator;
    litryn_blocks records, ledger;
    size_t source_length;
    litryn_u64 source_revision;
    litryn_u64 publication;       /* Object-local successful-publication serial, private. */
    litryn_u64 token_publication; /* Input token publication used by this ledger. */
    /* Test hooks: the retain of the records or of the ledger that fails (zero: none). */
    size_t test_record_retain_failure, test_ledger_retain_failure;
    size_t test_line_bytes; /* Read by a whole parse to find how lines begin (parser.c). */
    size_t root;
    litryn_incremental_stats stats;
    /* Private comparison only: every paragraph look ahead parsed afresh (parser.c). */
    bool test_disable_lookahead_memo;
};

/* Mutable parse-local builder, never published/shared. Keeps the full grammar's
 * O(1) Pratt wrapping and integer topology, then freezes a preorder region. */
typedef struct litryn_syntax_node_record
{
    litryn_syntax_node_info info;
    size_t parent, first_child, last_child, next_sibling;
    size_t checkpoint, serial;
    litryn_u32 closing_indent; /* A body's, as its record holds them. */
    bool closing_wrong;
    /* No node but a run of children of a body as the builder's `last` tree has them: its records
     * [first_child, last_child). */
    bool kept;
} litryn_syntax_node_record;

/* Children of a body that stand as they stood, in a body read again (parser.c, keep_children):
 * entries [old_first, old_end) of the last tree and what they hold, `nodes` nodes, now those from
 * `new_first` on, over `length` bytes that began at `old_start` and begin at `new_start`. The body
 * they were in is the last tree's entry `old_body` and began at byte `body_start`. */
typedef struct litryn_syntax_run
{
    size_t old_first, old_end, new_first, nodes;
    size_t old_start, new_start, length;
    size_t old_body, body_start;
    /* What a decision reads round the two bodies is the same (litryn_syntax_surroundings); with
     * `unnamed`, but for the names of calls round the old one, which went with the edit: whether
     * those were the calls round the new one is for the reader to tell. */
    bool alike, unnamed;
} litryn_syntax_run;

/* A standalone verdict at a position for a parser state (parser.c); `verdict` 0 for a free slot,
 * 1 not standalone, 2 standalone. */
typedef struct litryn_syntax_lookahead
{
    size_t position, depth, frames;
    unsigned char state, verdict;
} litryn_syntax_lookahead;

/* A builder's records, in blocks of LITRYN_SYNTAX_TABLE_BLOCK at stable addresses: appended
 * without doubling or copying, read by index, and cut back to a length on a roll back, its blocks
 * kept for what is appended next. */
#define LITRYN_SYNTAX_TABLE_SHIFT 7u
#define LITRYN_SYNTAX_TABLE_BLOCK ((size_t)1 << LITRYN_SYNTAX_TABLE_SHIFT)

typedef struct litryn_syntax_table
{
    litryn_vector blocks; /* unsigned char *, each LITRYN_SYNTAX_TABLE_BLOCK entries. */
    litryn_allocator allocator;
    size_t entry_size, length;
} litryn_syntax_table;

litryn_result litryn_syntax_table_append(litryn_syntax_table *table, const void *entry);

/* Entry `index`, below the table's length. */
static inline void *litryn_syntax_table_at(const litryn_syntax_table *table, size_t index)
{
    return ((unsigned char *const *)table->blocks.data)[index >> LITRYN_SYNTAX_TABLE_SHIFT] +
           (index & (LITRYN_SYNTAX_TABLE_BLOCK - 1)) * table->entry_size;
}

typedef struct litryn_syntax_builder
{
    litryn_allocator allocator;
    const litryn_syntax_tree *last; /* Whose records its kept nodes name; NULL without any. */
    litryn_vector runs;             /* litryn_syntax_run: those nodes as a freeze wrote them. */
    litryn_syntax_table nodes, diagnostics, checkpoints;
    /* The parser's own memo of a paragraph's look ahead (parser.c, standalone_ahead): an open
     * addressed table, its capacity a power of two, kept across the parser's roll backs. */
    litryn_vector lookahead;
    size_t lookahead_count;
    size_t source_length, root;
    size_t line_bytes; /* Read to find how lines begin. */
    litryn_u64 source_revision;
} litryn_syntax_builder;

/* What the tree holds, moved to a tree of its own; the tree goes on with a copy that shares every
 * record's block, to be updated in place. litryn_syntax_tree_exchange puts it back: each then holds
 * what the other did. */
litryn_result litryn_syntax_tree_hold(litryn_syntax_tree *tree, litryn_syntax_tree **out);
void litryn_syntax_tree_exchange(litryn_syntax_tree *a, litryn_syntax_tree *b);
litryn_result litryn_syntax_storage_init(litryn_syntax_tree *tree, litryn_allocator allocator);
void litryn_syntax_storage_destroy(litryn_syntax_tree *tree);
litryn_result litryn_syntax_builder_init(litryn_syntax_builder *b, litryn_allocator a);
void litryn_syntax_builder_destroy(litryn_syntax_builder *b);
litryn_result litryn_syntax_freeze(litryn_blocks *out, litryn_syntax_builder *builder, size_t root,
                                   size_t depth);

/* A parent immediately precedes its first child in node order. */
static inline size_t litryn_syntax_first_of(size_t parent, size_t children)
{
    return children ? parent + 1 : LITRYN_SYNTAX_NONE;
}

/* Read the node and, when requested, the id of its next sibling in one lookup.
 * A caller reading the structure alone may skip the token ledger. Then slice_count is zero. */
litryn_result litryn_syntax_read_node(const litryn_syntax_tree *tree, size_t id,
                                      litryn_syntax_node_info *out, size_t *next, bool slices);

/* Nodes in id order from `id`, read by one cursor over the records rather than a search per
 * node: each as litryn_syntax_tree_node, _first_child and _next_sibling give it. */
typedef struct litryn_syntax_walk
{
    const litryn_syntax_tree *tree;
    litryn_blocks_cursor records;
    size_t id, start;
    bool ended;
} litryn_syntax_walk;

litryn_result litryn_syntax_walk_begin(const litryn_syntax_tree *tree, size_t id,
                                       litryn_syntax_walk *out);
/* The next node and its first child and next sibling (LITRYN_SYNTAX_NONE where there is none);
 * false after the last. */
bool litryn_syntax_walk_next(litryn_syntax_walk *walk, litryn_syntax_node_info *info,
                             size_t *first_child, size_t *next_sibling);
/* A child found in the records' index, the others not read, however many there are:
 * LITRYN_SYNTAX_NONE for none. The first child of node `id` that ends at or after byte `at`: with
 * `at` + 1, the one holding byte `at`, as a node's children lie end to end. Its last child. And the
 * child of its parent before it. */
size_t litryn_syntax_child_reaching(const litryn_syntax_tree *tree, size_t id, size_t at);
size_t litryn_syntax_last_child(const litryn_syntax_tree *tree, size_t id);
size_t litryn_syntax_previous_sibling(const litryn_syntax_tree *tree, size_t id);
/* The bytes [*start, *end) of the lines of literal `id`: those between its delimiters, without a
 * line ending or spaces that are a delimiter's (FRONTEND "Literal groups"). Its lines are not read,
 * however many there are. False for another node. */
bool litryn_syntax_literal_lines(const litryn_syntax_tree *tree, size_t id, size_t *start,
                                 size_t *end);
/* Whether the literal at record `entry` is a \\verbatim's, as its lines were read; false for one
 * without a line. */
bool litryn_syntax_listing(const litryn_syntax_tree *tree, size_t entry);
size_t litryn_syntax_entry(const litryn_syntax_tree *tree, size_t id);
size_t litryn_syntax_parent_entry(const litryn_syntax_tree *tree, size_t entry);
const litryn_syntax_record *litryn_syntax_record_at(const litryn_syntax_tree *tree, size_t entry);
/* The node whose diagnostic `code` begins at byte `start`, LITRYN_SYNTAX_NONE for none: read back
 * from the last node that begins there or before it. */
size_t litryn_syntax_diagnosed(const litryn_syntax_tree *tree, litryn_syntax_diagnostic_code code,
                               size_t start);
const litryn_syntax_checkpoint *litryn_syntax_checkpoint_at(const litryn_syntax_tree *tree,
                                                            size_t entry);

typedef struct litryn_syntax_evidence_region
{
    size_t old_first, old_end, new_first, new_end; /* Direct Content-child intervals. */
    size_t old_start, old_length, new_start, new_length;
    size_t change_first, change_count;
} litryn_syntax_evidence_region;

/* Optional, owned, bounded transition evidence. No old records are borrowed.
 * The producer copies the exact transition before any parser publication. The
 * region array follows changes[] in the same allocation and has count capacity. */
typedef struct litryn_syntax_evidence
{
    litryn_allocator allocator;
    const litryn_syntax_tree *tree_identity; /* Comparison only; never dereferenced. */
    litryn_u64 old_publication, new_publication;
    litryn_text_transition transition;
    size_t old_owner, new_owner; /* Record coordinates of the source or of a body. */
    litryn_vector runs; /* litryn_syntax_run, in order, those of the regions that are alike. */
    size_t region_count, boundary_records;
    size_t record_views_published, ledger_views_published;
    bool full_fallback;
    litryn_text_change changes[];
} litryn_syntax_evidence;

static inline litryn_syntax_evidence_region *
litryn_syntax_evidence_regions(litryn_syntax_evidence *evidence)
{
    return (litryn_syntax_evidence_region *)(evidence->changes + evidence->transition.count);
}

static inline const litryn_syntax_evidence_region *
litryn_syntax_evidence_regions_const(const litryn_syntax_evidence *evidence)
{
    return (const litryn_syntax_evidence_region *)(evidence->changes + evidence->transition.count);
}

/* Parser implementation hook used only by evidence acquisition. Outputs remain
 * staged until the parser's normal publication succeeds. */
litryn_result litryn_syntax_update_staged(litryn_syntax_tree *tree, const litryn_source *source,
                                          const litryn_token_stream *tokens,
                                          const litryn_text_transition *transition,
                                          litryn_syntax_evidence *evidence);
#endif
