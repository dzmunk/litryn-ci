#ifndef LITRYN_SOURCE_HISTORY_H
#define LITRYN_SOURCE_HISTORY_H

#include "litryn/source.h"

/* Private reversible byte journal. No source owner, semantic handle or render
 * frame is retained. Caller serializes operations and applies batches to its
 * single Source. A prepared entry must be accepted or discarded before another
 * history operation. Acceptance after successful source apply cannot allocate. */
typedef struct litryn_source_history litryn_source_history;
typedef struct litryn_source_history_entry litryn_source_history_entry;

typedef struct litryn_source_history_info
{
    size_t steps;
    size_t cursor;
    size_t storage_bytes;
    size_t truncated;
    litryn_u64 content;
} litryn_source_history_info;

litryn_result litryn_source_history_create(litryn_allocator, size_t steps, size_t bytes,
                                           litryn_source_history **);
void litryn_source_history_destroy(litryn_source_history *);
litryn_source_history_info litryn_source_history_get(const litryn_source_history *);

/* Validate and copy complete forward/inverse batches before source commit.
 * NULL entry means byte-identical no-op. No-op/refusal preserves the redo tail.
 * Each entry owns a bounded caller command tag; the host maps tags to labels.
 * All failure outputs and history state remain unchanged. */
litryn_result litryn_source_history_prepare(litryn_source_history *, const litryn_source *,
                                            litryn_u64 revision, const litryn_source_edit *,
                                            size_t count, unsigned command,
                                            litryn_source_history_entry **);
/* prepare with an attachment the entry owns once accepted: opaque data the caller replays with
 * this step (a book transaction's other files, LANGUAGE_12 §7). `attachment_bytes` counts in the
 * history's byte budget; `release` frees it whenever the entry goes (discarded, evicted, dropped
 * with the redo tail, destroyed). Byte-identical edits with an attachment are INVALID_ARGUMENT.
 * On any failure the caller keeps the attachment. */
litryn_result litryn_source_history_prepare_attached(
    litryn_source_history *, const litryn_source *, litryn_u64 revision, const litryn_source_edit *,
    size_t count, unsigned command, void *attachment, size_t attachment_bytes,
    void (*release)(void *), litryn_source_history_entry **);
void litryn_source_history_discard(litryn_source_history_entry *);
/* A detached entry: another Source's edits validated and copied with their inverse as prepare
 * does, for an attachment to hold; NULL for byte-identical edits. Freed by discard. */
litryn_result litryn_source_history_entry_create(litryn_allocator, const litryn_source *,
                                                 litryn_u64 revision, const litryn_source_edit *,
                                                 size_t count, litryn_source_history_entry **);
/* Its forward (redo) or inverse batch, borrowed while the entry lives. */
void litryn_source_history_entry_batch(const litryn_source_history_entry *, bool redo,
                                       const litryn_source_edit **, size_t *);
size_t litryn_source_history_entry_storage(const litryn_source_history_entry *);
void litryn_source_history_accept(litryn_source_history *, litryn_source_history_entry *);

/* Borrowed batch valid until history changes. Returns INVALID_ARGUMENT if no
 * step exists. After applying exactly this batch successfully, advance without
 * allocation using replay_accept. Refused apply must not advance. */
litryn_result litryn_source_history_replay(const litryn_source_history *, bool redo,
                                           const litryn_source_edit **, size_t *, unsigned *);
/* Exact affected byte interval in the restored state. This is a source reveal
 * fallback, not a semantic/native selection or an old geometry bookmark. */
litryn_result litryn_source_history_replay_range(const litryn_source_history *, bool redo,
                                                 size_t *start, size_t *length);
void litryn_source_history_replay_accept(litryn_source_history *, bool redo);
/* The attachment of the step replay would apply, or NULL (none, or no such step). */
const void *litryn_source_history_replay_attachment(const litryn_source_history *, bool redo);

#endif
