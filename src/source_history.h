#ifndef LITRYN_SOURCE_HISTORY_H
#define LITRYN_SOURCE_HISTORY_H

#include "litryn/source.h"
#include "litryn/vector.h"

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
    bool provisional; /* The text stands on provisional steps, and nothing else waits for Redo. */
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
 * this step (a book transaction's other files, LANGUAGE §7). `attachment_bytes` counts in the
 * history's byte budget; `release` frees it whenever the entry goes (discarded, evicted, dropped
 * with the redo tail, destroyed). Byte-identical edits with an attachment are INVALID_ARGUMENT.
 * On any failure the caller keeps the attachment. */
litryn_result litryn_source_history_prepare_attached(
    litryn_source_history *, const litryn_source *, litryn_u64 revision, const litryn_source_edit *,
    size_t count, unsigned command, void *attachment, size_t attachment_bytes,
    void (*release)(void *), litryn_source_history_entry **);
/* One typed edit as Undo steps (EDITOR_APP "Typing and Undo"; the caller decides where its steps
 * fall). Its first step carries its deletion and the last `suffix` bytes of its insertion
 * (closing bytes after the typed text). Cut the rest at `cuts` (ascending byte offsets strictly
 * between zero and insert_length - suffix) into steps of their own. With `join` the first
 * step joins the newest step instead of opening one: that step must be the current one (no redo
 * tail), one edit with no attachment, whose insertion `edit` starts in or at the end of (typing
 * goes on inside the formatting a step wrote around its text), and all `edit` deletes is of that
 * insertion (a space spelled anew before the word typed after it).
 * Every step is built before commit, so accept still allocates nothing; INVALID_ARGUMENT (a join
 * or a cut that does not fit) and LIMIT (past the steps or bytes) change nothing. NULL entry
 * means a byte-identical no-op, as prepare. */
litryn_result litryn_source_history_prepare_typed(litryn_source_history *, const litryn_source *,
                                                  litryn_u64 revision,
                                                  const litryn_source_edit *edit, unsigned command,
                                                  bool join, const size_t *cuts, size_t cut_count,
                                                  size_t suffix, litryn_source_history_entry **);
/* A typed deletion joined to the newest step (EDITOR_APP "Typing and Undo"): Backspace or Delete
 * held, its deletions one Undo step. `edit` deletes and inserts nothing, and the newest step
 * must be the current one (no redo tail), one edit with no attachment that only deleted, and
 * `edit` must reach its place: ending there (Backspace), starting there (Delete), or going round
 * it, as the deletion of a last letter takes its line or its formatting. The joined step deletes
 * both spans at once. INVALID_ARGUMENT (no such step) and LIMIT (past the bytes) change nothing;
 * the caller then prepares the deletion as a step of its own. */
litryn_result litryn_source_history_prepare_deleted(litryn_source_history *, const litryn_source *,
                                                    litryn_u64 revision,
                                                    const litryn_source_edit *edit,
                                                    unsigned command,
                                                    litryn_source_history_entry **);
/* Frees a prepared entry (and the further steps a typed one holds). */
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

/* Where the caret or selection stood beside a step: [start, start + length) in the bytes then, with
 * a tag the caller gives it (its kind and sides). */
typedef struct litryn_source_history_place
{
    size_t start, length;
    unsigned tag;
} litryn_source_history_place;

/* The places just before and just after the caller's edit (either may be NULL: not known), given to
 * the step or steps it added, which made the history's content other than `content`, the content
 * before it; with none added, or a redo tail, nothing. A step that joined the one before it keeps
 * that step's place before, so a run's is where the run began; between the steps of one typed edit
 * the caret stands inset bytes before each insertion's end. Held in the steps themselves, whose
 * size the byte budget counts. Allocation-free. */
void litryn_source_history_places(litryn_source_history *, litryn_u64 content,
                                  const litryn_source_history_place *before,
                                  const litryn_source_history_place *after, size_t inset);
/* The place replay would return to, in the bytes after it: just before the step for Undo, just
 * after it for Redo; false when the step holds none. */
bool litryn_source_history_replay_place(const litryn_source_history *, bool redo,
                                        litryn_source_history_place *out);
/* The attachment of the step replay would apply, or NULL (none, or no such step). */
const void *litryn_source_history_replay_attachment(const litryn_source_history *, bool redo);

/* The newest step, which gave `text`, was set on a paragraph with nothing typed in it. It stands
 * only until the person goes on elsewhere, or for good where it is `lasting`. Where it gives back
 * the bytes before the steps under it that do not last, it goes with them; where it gives back
 * bytes that stood for good before that, so do these. Without memory to tell, `lasting` holds. */
void litryn_source_history_set_empty(litryn_source_history *, const unsigned char *text,
                                     bool lasting);
/* Every step stands for good from here: the bytes were saved with them. */
void litryn_source_history_settle(litryn_source_history *);

/* The newest steps that stand only until the person goes on elsewhere, taken back at once. */
typedef struct litryn_source_history_withdrawal
{
    size_t steps; /* None where the newest stands for good, or one that does waits for Redo. */
    litryn_source_edit edit; /* What gives the bytes before them. */
    bool same;               /* The bytes are those as they stand. */
    litryn_source_history_place
        place; /* Where the newest left the caret; start SIZE_MAX, unknown. */
} litryn_source_history_withdrawal;

/* What withdrawing changes in `text`, the bytes as they stand; what the edit inserts is in `bytes`.
 * Once it is made, withdraw_accept drops its steps, and what waits for Redo with them, without
 * allocating. */
litryn_result litryn_source_history_withdraw(const litryn_source_history *,
                                             const unsigned char *text, litryn_vector *bytes,
                                             litryn_source_history_withdrawal *out);
void litryn_source_history_withdraw_accept(litryn_source_history *, size_t steps);

#endif
