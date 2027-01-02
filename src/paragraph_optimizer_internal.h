#ifndef LITRYN_PARAGRAPH_OPTIMIZER_INTERNAL_H
#define LITRYN_PARAGRAPH_OPTIMIZER_INTERNAL_H
#include "driver_rows.h"
#include "justification_internal.h"
#include "line_compose_internal.h"
#include "litryn/vector.h"
#include "paragraph_optimizer.h"
#include "paragraph_plan_stage.h"
#include "text_notes.h"

/* The most hyphens one paragraph's `hyphenate-across` bars, one composition each. */
#define LITRYN_OPTIMIZER_ACROSS_BARS 4

/* What of a paragraph says which automatic hyphens may not end a line of it where it stands:
 * `hyphenate-across` (litryn_paragraph_scoring.across), and with it the fewest lines a split of it
 * may leave before and after, which barring one may not break. Zeros where it bars none. */
typedef struct litryn_optimizer_across
{
    unsigned char bars, before, after;
} litryn_optimizer_across;

typedef struct litryn_optimizer_region_sample
{
    litryn_layout_unit measure, extent;
    litryn_u64 start;
    /* Its first line's baseline (litryn_paragraph_flow.first_kinds): the kind and the length. */
    litryn_u64 first;
    litryn_layout_unit first_length;
    /* The end of the run of regions equal to this one from it. */
    size_t run_end;
} litryn_optimizer_region_sample;

/* A staged generation owns the same region samples and range partition
 * supplied by its flow, independently of the borrowed input's lifetime; and its wraps' blocks, as
 * the flow lists them, and where a region of it is shaped, every region's shape. */
typedef struct litryn_optimizer_region_store
{
    litryn_layout_unit widest, narrowest; /* Of the measures its regions have. */
    litryn_vector samples, ranges, wraps, shapes;
    size_t count;
} litryn_optimizer_region_store;

litryn_result litryn_optimizer_region_store_init(litryn_optimizer_region_store *, litryn_allocator);
void litryn_optimizer_region_store_destroy(litryn_optimizer_region_store *);
litryn_result litryn_optimizer_regions_stage(litryn_optimizer_region_store *,
                                             const litryn_paragraph_flow *);

/* The regions [first, end) where text may be placed otherwise than a store's flow placed it from
 * the same cursor: first SIZE_MAX for none, end SIZE_MAX where the two have not as many. */
typedef struct litryn_optimizer_regions_change
{
    size_t first, end;
} litryn_optimizer_regions_change;

/* As their columns differ: measures, extents, page starts and first baselines. Text in a region
 * reads the extent of the one after it too, which a keep asks (litryn_optimizer_keep_violation),
 * and whether any later one is tall enough (litryn_optimizer_later_holds). */
litryn_optimizer_regions_change
litryn_optimizer_columns_changed(const litryn_optimizer_region_store *was,
                                 const litryn_paragraph_flow *now);
/* As those do, given, or their wraps' blocks or shapes. */
litryn_optimizer_regions_change
litryn_optimizer_rooms_changed(const litryn_optimizer_region_store *was,
                               const litryn_paragraph_flow *now,
                               litryn_optimizer_regions_change columns);

/* Whether text from region `from` on, the virtual suffix past the last, reads of the regions what
 * the store's flow had there, `c` being how the two differ. */
bool litryn_optimizer_regions_stand(const litryn_optimizer_region_store *was,
                                    const litryn_paragraph_flow *now,
                                    const litryn_optimizer_regions_change *c, size_t from);

const litryn_optimizer_region_sample *
litryn_optimizer_region_at(const litryn_optimizer_region_store *, size_t position);
litryn_result litryn_optimizer_region_key(const litryn_optimizer_region_store *,
                                          const litryn_paragraph_flow *, size_t first,
                                          litryn_vector *key);

typedef struct litryn_optimizer_range
{
    size_t start, end;
} litryn_optimizer_range;

/* Optimizer implementations only: shared storage/topology/evaluation/publication.
 * Candidate line/mandatory/authored values are immutable after collection;
 * first_state/state_count are destination search bookkeeping, reset per segment. */
struct litryn_paragraph_optimizer_result
{
    litryn_allocator allocator;
    const litryn_typesetting_result *typesetting;
    litryn_vector paragraphs, lines, expansion_lines;
    size_t line_count; /* Current numbering, including the held ranges. */
    /* After a local edit's walk, its generation's plans and where each stands
     * (paragraph_starts.h): the paragraphs and lines these ranges name are read there. */
    const litryn_driver_sequence *plans, *starts;
    litryn_plan_ranges held_paragraphs, held_lines;
    size_t held_region; /* The region of the last held line, while the walk places after it. */
    /* The walk's (litryn_paragraph_optimizer_report.stretches). */
    litryn_stretch_list stretch_list;
    litryn_paragraph_stretches stretches;
    litryn_paragraph_totals totals;
    litryn_line_compose_result *composition;
    litryn_justification_result *justification;
    litryn_font_expansion_result *expansion;
    litryn_tracking_result *tracking;
    litryn_margin_protrusion_result *protrusion;
    litryn_vector tracking_lines;
    /* Its runs of one span class and how the columns that end them balance, one reference. */
    struct litryn_optimizer_bands *bands;
    /* With tables, where each row placed in this build ended (litryn_optimizer_foot); a held one's
     * place follows from its plans (litryn_paragraph_row_read). */
    litryn_vector feet;
    /* With footnotes: how many of their lines stand in the regions up to each one
     * (litryn_optimizer_taken_by), from which the regions' areas and a note line's place follow
     * with the notes' own measurements. For the regions from taken_from on, all of them where every
     * paragraph was placed, `taken` (size_t) says it, and past its end notes_taken; for those
     * before, the runs and the plans that left them do. The regions hold notes_held of the lines,
     * the first notes_placed of all standing there; the others stack in the virtual suffix past
     * region_count from notes_virtual. */
    litryn_vector taken;
    size_t taken_from, notes_taken, notes_held;
    struct litryn_note_measurements *notes;
    size_t notes_placed, region_count;
    litryn_layout_unit notes_virtual;
    /* With the flow's own objects: each where it stands, as written (litryn_paragraph_object), and
     * the flow's blocks with theirs (view.objects and wraps). */
    litryn_vector objects, wraps;
};

static inline size_t litryn_optimizer_paragraph_count(const litryn_paragraph_optimizer_result *r)
{
    return r->paragraphs.length + r->held_paragraphs.held;
}

enum
{
    LITRYN_PLAN_HAS_OVERFLOW = 1,
    LITRYN_PLAN_HAS_BEYOND = 2,
    LITRYN_PLAN_OPENS_TABLE = 4,
    LITRYN_PLAN_ENDS_TABLE = 8,
    LITRYN_PLAN_GAVE = 16 /* Something gave way there (litryn_paragraph_gave). */
};

/* What a whole generation's plans add up to. */
void litryn_optimizer_plan_totals(litryn_paragraph_totals *t, const litryn_driver_sequence *plans);

const litryn_paragraph_optimizer_paragraph *
litryn_optimizer_plan_summary(const struct litryn_optimizer_plan *, litryn_u64 *identity);

litryn_paragraph_optimizer_paragraph
litryn_optimizer_plan_paragraph(const struct litryn_optimizer_plan *, size_t index,
                                size_t first_line);

/* A search writes only after the last held range. Its group, including
 * any trial lines, is contiguous in the fresh array. Earlier groups and
 * the complete result are read through the selection directory. */
static inline size_t litryn_optimizer_active_index(const litryn_paragraph_optimizer_result *r,
                                                   size_t line)
{
    return line - r->held_lines.held;
}

static inline litryn_paragraph_optimizer_paragraph *
litryn_optimizer_active_paragraph(const litryn_paragraph_optimizer_result *r, size_t pi)
{
    return (litryn_paragraph_optimizer_paragraph *)r->paragraphs.data +
           (pi - r->held_paragraphs.held);
}

/* The floor a balanced frame's columns gave a paragraph, and the keep that raised it, broken at
 * the paragraph `cause` after the first of those the frame has. */
typedef struct litryn_balanced_floor
{
    size_t region, cause;
    litryn_paragraph_keep_reason reason;
} litryn_balanced_floor;

/* How the columns that end a run balance (paragraph_balance.c), found once for every build and
 * generation that has them so: their regions, and the run's last paragraphs, from the keep group on
 * that holds their first line, which with their places is all that this follows from. Where the
 * columns end at an extent less than their own, that, each of the paragraphs' floors, and where the
 * run's last lines, all of theirs, stand; else none: they stay as they were placed. */
typedef struct litryn_balanced_frame
{
    litryn_allocator allocator;
    size_t references;
    litryn_paragraph_balance balance;
    size_t paragraphs;
    litryn_vector floors; /* litryn_balanced_floor */
    litryn_vector places; /* litryn_paragraph_flow_line */
} litryn_balanced_frame;

/* One more reference to it (NULL for none), and one less. */
litryn_balanced_frame *litryn_balanced_frame_held(litryn_balanced_frame *);
void litryn_balanced_frame_drop(litryn_balanced_frame *);
bool litryn_balanced_frame_equal(const litryn_balanced_frame *, const litryn_balanced_frame *);

/* Paragraphs of one span class one after another (litryn_paragraph_flow.span_columns). A text
 * without spans is one run. */
typedef struct litryn_optimizer_run
{
    size_t paragraph, line;     /* Its first ones, */
    litryn_optimizer_cursor at; /* and where it opens: its first region's top. */
    unsigned columns;           /* That each of its paragraphs spans (zero: none), */
    bool right;                 /* whether from the right, */
    litryn_layout_unit measure; /* and how wide. */
    /* Where another class follows, it is closed: before region `end`, the next run's first, with
     * the note lines [pending, due) owed there. */
    bool closed;
    size_t end, pending, due;
    /* With footnotes, from region `leaves` on (SIZE_MAX: none) its plans do not say what its
     * regions had taken: the columns it balanced, or those it closed after its last paragraph. How
     * many of its note lines were owed as each was left is at [owed_at, + owed_count) of the
     * runs' `owed`, none past those. */
    size_t leaves, owed_at, owed_count;
    /* How the columns that it ends in, or the text with it, balance, one reference: NULL for none,
     * or while the run goes on; and the first of the paragraphs and of the lines that have their
     * places from that. */
    litryn_balanced_frame *balanced;
    size_t balanced_paragraph, balanced_line;
} litryn_optimizer_run;

/* A frame of a flow with spans, as the flow gives it: its columns in the given regions, their
 * height, its first region's page bits (bit 1 a page, bits 2 and 3 its side), and whether its
 * columns balance where the text ends (column-balance). */
typedef struct litryn_optimizer_frame
{
    size_t first, columns;
    litryn_layout_unit extent;
    unsigned char page;
    bool balanced;
} litryn_optimizer_frame;

/* A text's runs (paragraph_bands.c), shared by a result and the generation it leaves. With spans,
 * its frames too, and the regions as composition made them, each closed one at the height its band
 * closed at, and their bands (view.regions, view.bands). */
typedef struct litryn_optimizer_bands
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector runs;    /* litryn_optimizer_run */
    litryn_vector frames;  /* litryn_optimizer_frame */
    litryn_vector regions; /* litryn_paragraph_region */
    litryn_vector bands;   /* litryn_paragraph_band */
    litryn_vector owed;    /* size_t (litryn_optimizer_run.owed_at) */
} litryn_optimizer_bands;

litryn_optimizer_bands *litryn_optimizer_bands_held(litryn_optimizer_bands *);
void litryn_optimizer_bands_drop(litryn_optimizer_bands *);
bool litryn_optimizer_bands_equal(const litryn_optimizer_bands *, const litryn_optimizer_bands *);

/* The run being placed, the last. */
static inline litryn_optimizer_run *litryn_optimizer_last_run(const litryn_optimizer_bands *s)
{
    return (litryn_optimizer_run *)s->runs.data + s->runs.length - 1;
}

/* How a run is found. */
typedef enum litryn_optimizer_run_by
{
    LITRYN_RUN_PARAGRAPH,
    LITRYN_RUN_LINE,
    LITRYN_RUN_REGION
} litryn_optimizer_run_by;

/* The run that holds paragraph, line or region `at`: the last that begins no later. */
static inline litryn_optimizer_run *litryn_optimizer_run_at(const litryn_optimizer_bands *s,
                                                            size_t at, litryn_optimizer_run_by by)
{
    litryn_optimizer_run *runs = s->runs.data;
    size_t low = 0;
    size_t high = s->runs.length;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_optimizer_run *run = &runs[middle];
        if ((by == LITRYN_RUN_LINE     ? run->line
             : by == LITRYN_RUN_REGION ? run->at.region
                                       : run->paragraph) <= at)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return runs + low;
}

/* Region `region`'s band; NULL past them all and without spans. */
static inline const litryn_paragraph_band *litryn_optimizer_band_at(const litryn_optimizer_bands *s,
                                                                    size_t region)
{
    return region < s->bands.length ? (const litryn_paragraph_band *)s->bands.data + region : NULL;
}

typedef struct litryn_optimizer_candidate
{
    /* Its lines' end. Their earliest start, past the last mandatory break before it, is
     * line.logical_start. */
    litryn_line_plan_line line;
    size_t word_start; /* Where the word that an automatic hyphen breaks begins. */
    bool mandatory, terminal, authored;
    bool last;   /* Its lines end the paragraph. */
    bool unsafe; /* A base break that requires reshaping (litryn_linebreak_shape_safety). */
    /* A base break right after a hard hyphen (U+002D, U+2010) or an en dash: its line ends in a
     * hyphen as a hyphenated one does, for the consecutive-hyphen and final-hyphen demerits. */
    bool hyphen_end;
    /* A break inside inline maths (math_parse.h): TeX's penalty there, squared into its line's
     * demerits; zero for any other break. */
    litryn_u32 penalty;
    size_t first_state, state_count;
    /* The line count of its best state, set once its states are admitted (litryn_optimizer_
     * line_window_mark): the window of lines measures from it. */
    size_t best_lines;
    bool preparation_checked;
    litryn_compose_prepared_boundary *prepared;
} litryn_optimizer_candidate;

/* One row of a paragraph's text with the breaks (linebreak.h) and the automatic hyphens
 * (hyphenation.h) it holds, NULL for none: the number of its first candidate, its first byte, and
 * the byte past the last mandatory break before it. */
typedef struct litryn_optimizer_candidate_row
{
    const litryn_paragraph_result *breaks, *hyphens;
    size_t first, start, segment;
} litryn_optimizer_candidate_row;

/* So many candidates are made at once. */
enum
{
    LITRYN_OPTIMIZER_CANDIDATE_BLOCK = 64
};

/* A paragraph's candidates in order: its rows' breaks and automatic hyphens, numbered as its
 * searches begin and made with their block when one of it is first asked for
 * (litryn_optimizer_candidate_at), so that a search makes those it comes to. One search takes a
 * part of them (litryn_optimizer_candidates_part): `count` from the paragraph's `first` on, which
 * it numbers from zero, their lines' text beginning at byte `start`. */
typedef struct litryn_optimizer_candidates
{
    size_t paragraph; /* SIZE_MAX for none. */
    litryn_typesetting_paragraph text;
    size_t all; /* The paragraph's. */
    size_t first, count, start;
    bool whole;         /* Taken to the paragraph's last, whatever mandatory ones come before it. */
    litryn_vector rows; /* litryn_optimizer_candidate_row */
    litryn_vector values; /* Room for `all` candidates; those of the blocks made are set. */
    litryn_vector blocks; /* A byte each: whether it is made. */
    size_t made;          /* The candidates made in this build. */
} litryn_optimizer_candidates;

/* Where a keep group started (litryn_optimizer_build's loop): its first paragraph, the result's
 * line count then, the cursor, and the region of the line before it where that is held
 * (litryn_optimizer_line_region). Placing it again rewinds to it. */
typedef struct litryn_optimizer_group
{
    size_t paragraph, line;
    litryn_optimizer_cursor cursor;
    size_t held_region;
} litryn_optimizer_group;

/* What the search knows of the lines that can begin where a state ends: the least measure one of
 * them has no overflow at (zero: none was looked at), and whether no other can have less. */
typedef struct litryn_optimizer_least
{
    litryn_layout_unit measure;
    bool whole;
} litryn_optimizer_least;

/* One selection normally sets one line. A terminal edge can set two. */
enum
{
    LITRYN_OPTIMIZER_EDGE_LINES = 2
};

typedef struct litryn_optimizer_state
{
    size_t predecessor, candidate;
    size_t automatic, discretionaries, lines;
    litryn_u64 score, overflow;
    litryn_u32 parts; /* 65536ths of a demerit beyond score (LITRYN_PARAGRAPH_DEMERIT_PARTS). */
    litryn_paragraph_fitness fitness;
    /* With a hyphenate limit (litryn_paragraph_scoring.hyphenate_limit), the consecutive lines
     * ending here in a hyphen, at most the limit (each more bars the same); zero without one, so
     * that states merge as they do with no limit. */
    litryn_u32 hyphens;
    /* The furthest from tolerance of the lines its last edge set (litryn_paragraph_tolerance). */
    litryn_paragraph_tolerance tolerance;
    litryn_optimizer_least least; /* Of the lines from it on, beside a wrap or in a shape. */
    litryn_compose_prefix *prefix;
    litryn_paragraph_optimizer_line records[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_paragraph_expansion_line expansion_records[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_paragraph_tracking_line tracking_records[LITRYN_OPTIMIZER_EDGE_LINES];
    size_t record_count;
    litryn_optimizer_cursor cursor;
    /* The furthest place a path merged into this state could stand at. */
    litryn_paragraph_depth furthest;
    litryn_compose_prepared_boundary *prepared;
    /* Its last line ends in a hyphen (litryn_optimizer_candidate.hyphen_end, or a discretionary
     * break), which the next line's consecutive-hyphen and final-hyphen demerits read. */
    bool discretionary;
    bool retired; /* Overfull here and on every later break: extend it no further. */
    bool merged;  /* A path that stood elsewhere was merged into it (litryn_optimizer_admit). */
    bool fast_records;
    /* Made from a kept search without its prepared boundary (PARAGRAPH_OPTIMIZATION "Resumed
     * search"): its candidate is prepared again if the state is selected. */
    bool prepare_selected;
    /* The last state of a stretch of a kept selection (PARAGRAPH_OPTIMIZATION "Resumed search"),
     * standing for every state of it: the head's before a checkpoint, or the tail's from the
     * convergence on (litryn_optimizer_taken_before). Its lines are that record's plan's
     * (litryn_optimizer_resume_found), and none of the others is a state of the search. */
    bool taken;
} litryn_optimizer_state;

/* A table's cell whose last row is still to close: its paragraphs [paragraph, past) and lines
 * [first, end), where they and its bottom inset end, the rows still to close and its alignment in
 * them (0 top, 1 center, 2 bottom). */
typedef struct litryn_optimizer_cell
{
    size_t paragraph, past, first, end;
    litryn_optimizer_cursor foot;
    unsigned rows;
    unsigned char align;
} litryn_optimizer_cell;

/* A cell of a table's header or footer rows, placed in this build, as it counts where they stand
 * again: the paragraph that closes it, how high it is in the region it ends in and the rows it
 * spans; and, for their row of its number among them, how far down the cells ending there reach
 * (paragraph_tables.c). */
typedef struct litryn_optimizer_again
{
    size_t paragraph, rows;
    litryn_layout_unit height, low;
    bool top; /* It stands at its region's top. */
} litryn_optimizer_again;

/* Where a table's row ended, one placed in this build (litryn_paragraph_row_foot): the paragraph
 * that closes it, the result's lines then, and what it left free for its table's footer rows. */
typedef struct litryn_optimizer_foot
{
    size_t paragraph, end, region;
    litryn_layout_unit used, reserved;
} litryn_optimizer_foot;

/* A table opened (paragraph_tables.c): what its rows read beside the cursor from one keep group to
 * the next. */
typedef struct litryn_optimizer_table
{
    size_t first, region; /* The paragraph that opens it; the region its first row stands in. */
    /* Its header rows' extent, one below another, and what its body rows hold back for its footer
     * rows'. */
    litryn_layout_unit header, reserve;
    litryn_optimizer_foot above; /* The row above the next one placed, where a walk holds it. */
    /* The first keep group it was placed in: since, a tie before it may have given way. None where
     * a walk holds its first paragraph (litryn_optimizer_walk). */
    litryn_optimizer_group group;
    bool held;
    /* What it holds back is known to be right; else the objects of its keep groups wait until its
     * footer rows are placed, and `waiting` says that some do. `learnt`: this build learnt it. */
    bool settled, waiting, learnt;
    bool whole; /* Its rows all keep together (litryn_paragraph_keep.together): none is known to
                 * part. */
} litryn_optimizer_table;

/* What was learnt of the table that paragraph `first` opens. */
typedef struct litryn_optimizer_table_learnt
{
    size_t first;
    /* Whenever it opens again: what its body rows hold back, where that was `measured`, settled as
     * its footer rows' extent or, for nothing, to learn that. */
    litryn_layout_unit reserve;
    bool measured, settled;
    /* Until the text is placed again from before what told it: that its rows do not all keep
     * together, the last paragraph that told so, up to which an edit asks again (0 for none), and
     * those that close a row which parts from the next in spite of litryn_paragraph_keep.pair,
     * SIZE_MAX for none. */
    bool splits;
    size_t told, parted[2];
} litryn_optimizer_table_learnt;

/* What the plan of a cell's paragraph has beside its paragraph's own. */
typedef struct litryn_optimizer_row
{
    /* Its lines stand that much lower than where it starts says: their cell's alignment. */
    litryn_layout_unit down;
    /* It closes a cell: from where it starts to where the next paragraph does, the row's top or,
     * where it closes a row too, past that row, its notes and the space below its table; and the
     * row's own foot, as the region it stands in has it from there, and what it held back. */
    bool closes;
    /* It closes a row that keeps with the next one, or did until the table was known not to stand
     * whole: an edit of either places both again. */
    bool open;
    litryn_optimizer_cursor next;
    litryn_layout_unit foot, reserved;
    /* It opens or ends a table; opening it, the litryn_optimizer_table's. */
    bool opens, ends;
    litryn_layout_unit header, reserve;
    /* With footnotes, how many more of their lines than where its paragraph starts stood as the
     * text left each of exit_count regions, from the `went`th after its paragraph's first on (all
     * modular): the row's first paragraph those that the row went past as it opened, and one that
     * closes a cell those from the row's top on. None of the first ones where none more stood and
     * the plan says none of its own. */
    size_t *exits;
    size_t went, exit_count;
} litryn_optimizer_row;

/* A free paragraph's breaks as a keep group first selected them (free_breaks): its path, at [*_at,
 * + *_count) of the builder's group vectors, its kept record (one reference), its peak states and
 * the work it did. */
typedef struct litryn_optimizer_group_breaks
{
    size_t paragraph, found_at, found_count, fresh_at, fresh_count;
    litryn_layout_unit measure; /* builder.free_measure. */
    const struct litryn_optimizer_record *record;
    size_t peak_active_states, states, edges, refused_edges, materialized_edges, safe;
} litryn_optimizer_group_breaks;

/* A note line where bodies are split (`split`): its lane, how far the lane is filled above it, and
 * the heights of the lines before it stacked in one lane, as the virtual suffix sets them. */
typedef struct litryn_note_lane
{
    litryn_u64 lane;
    litryn_layout_unit used, stacked;
} litryn_note_lane;

typedef struct litryn_note_measurements
{
    litryn_allocator allocator;
    size_t references;
    /* The heights of the bodies' lines summed, in order, from zero (one more than the lines), and
     * each note's first line among them (note_count + 1 entries), known after their phase; a short
     * drop cap's missing lines are its last line's, and a split paragraph's lanes' band is its last
     * line's, its other lines' zero. joins: per line, a litryn_note_join to the next. lanes: per
     * line where some paragraph is split, else empty. */
    litryn_vector tops, first, joins, lanes;
    litryn_layout_unit gap, measure; /* The bodies' (litryn_optimizer_body_measure). */
    /* Where the notes of the text they were made for stand, held, and how many paragraphs their
     * bodies have. */
    litryn_text_notes notes;
    size_t paragraphs;
} litryn_note_measurements;

static inline size_t litryn_note_line_count(const litryn_note_measurements *m)
{
    return m->tops.length ? m->tops.length - 1 : 0;
}

/* The height of the notes' lines [from, to), of the one line `line`, and whether it goes with the
 * next. */
static inline litryn_layout_unit litryn_note_extent(const litryn_note_measurements *m, size_t from,
                                                    size_t to)
{
    const litryn_layout_unit *tops = m->tops.data;
    return tops[to] - tops[from];
}

static inline litryn_layout_unit litryn_note_height(const litryn_note_measurements *m, size_t line)
{
    return litryn_note_extent(m, line, line + 1);
}

/* How a note's line goes with the next: not, as its paragraph's keeps ask (`orphans`, `widows`,
 * `keep-together`), which can give way, or placed as one (a drop cap's, a split paragraph's). */
typedef enum litryn_note_join
{
    LITRYN_NOTE_PARTS,
    LITRYN_NOTE_KEPT,
    LITRYN_NOTE_ONE
} litryn_note_join;

static inline litryn_note_join litryn_note_joined(const litryn_note_measurements *m, size_t line)
{
    return (litryn_note_join)((const unsigned char *)m->joins.data)[line];
}

/* A line of a note as it is measured: its height, how it goes with the next, and where bodies are
 * split its lane, how far that is filled above it, and what it adds to the lines stacked in one. */
typedef struct litryn_note_line
{
    litryn_layout_unit height;
    litryn_note_join join;
    litryn_u64 lane;
    litryn_layout_unit used, stacked;
} litryn_note_line;

/* Line n of a body's paragraph, asked for in order. */
typedef litryn_result (*litryn_note_line_fn)(void *user, size_t n, litryn_note_line *);

/* The notes marked in what is placed as one (a line, a table's row, a lane part): the notes
 * [first, last), the end of the last one's lines that stand with it, what they add to the region's
 * area, the gap included where it was empty, and of that the lines owed before them. `cut`: only
 * as many of them stand with it as its region holds. `over`: no region from there on holds the
 * text: it stands past its region's end, which it fills, and its notes follow it. */
typedef struct litryn_note_claim
{
    size_t first, last, end;
    litryn_layout_unit demand, owed;
    bool cut, over;
} litryn_note_claim;

/* What is placed as one, as its notes ask: its logical bytes [start, end) and its paragraph (a
 * table row's closing one), of whose lines `before` stand before it and `lines` with it, its last
 * or not. `row`: a table's row; what a cell holds leaves its notes to it. */
typedef struct litryn_note_text
{
    size_t start, end, paragraph, before, lines;
    bool last, row;
} litryn_note_text;

/* The flow's own objects while the text is set (paragraph_objects.c). */
typedef struct litryn_optimizer_objects
{
    litryn_paragraph_flow *flow; /* The builder's own, whose blocks are the result's; NULL: none. */
    /* Whose each block of the result is; the keep groups placed so far; the blocks of the object
     * being placed. */
    litryn_vector owners, groups, blocks;
    size_t end; /* One past the last region a block of theirs was put in; zero: none was. */
    /* The furthest the text had asked where it placed one by its line (its end INT64_MIN: it placed
     * none): one at a column's top or foot that stands there has it placed again. */
    litryn_paragraph_depth placed;
    /* The region its keep group was moved on to for the object placed next; zero: none. */
    size_t on;
} litryn_optimizer_objects;

/* What a build left its store (paragraph_reuse_internal.h). */
typedef struct litryn_plan_generation litryn_plan_generation;

/* A run of regions found alike, [from, to). */
typedef struct litryn_optimizer_rooms
{
    size_t from, to;
    litryn_layout_unit height;
} litryn_optimizer_rooms;

typedef struct litryn_optimizer_builder
{
    const litryn_paragraph_optimizer_request *request;
    litryn_paragraph_optimizer_request active_request;
    litryn_paragraph_optimizer_result *result;
    litryn_paragraph_optimizer_report report;
    litryn_typesetting_view text;
    litryn_line_compose_request composition;
    litryn_compose_evaluator *evaluator;
    /* moved: what placing moved on or cut (litryn_optimizer_moved), ascending by paragraph; every
     * other paragraph starts where the flow says, uncut. notes_give: the paragraph's being
     * placed. */
    litryn_vector states, reverse, moved;
    litryn_optimizer_candidates *candidates; /* Those of the paragraph being set. */
    size_t notes_give;
    litryn_paragraph_interactive_options options;
    litryn_spacing_intrinsic_policy_fn intrinsic;
    void *intrinsic_user;
    struct litryn_optimizer_fast_index *fast;
    litryn_plan_generation *reuse_staging;
    /* The entry, plus one, whose plan this paragraph replays at another cursor; zero none. It is
     * one of reuse_replayed_from's entries: the store's last generation or its partner's. */
    size_t reuse_replayed;
    const litryn_plan_generation *reuse_replayed_from;
    /* litryn_line_compose_take: the lines the composition takes, with every stage's records of
     * them. */
    litryn_vector kept_takes;
    /* Every paragraph outside the runs reuse_changes states has the signature of the one it was of
     * the store's last generation's reuse_was (reuse_keep), and so its plan inputs. */
    litryn_edit_index reuse_changes;
    size_t reuse_was;
    /* The regions other than the last generation's, by their columns and by their room, and other
     * than its partner's by their columns. */
    litryn_optimizer_regions_change reuse_columns, reuse_rooms, reuse_partner_columns;
    /* The last region a line of the keep group being placed was tried in, in any of its tries, and
     * how far those asked. */
    size_t reached;
    litryn_paragraph_depth asked;
    litryn_optimizer_objects objects;
    /* One offset for each changed run. A single splice needs no allocation. */
    size_t reuse_offset;
    litryn_vector reuse_offsets;
    litryn_vector origin_claims; /* litryn_plan_claim, in staging order. */
    bool interactive;
    bool turning;
    bool table_redo;
    bool reuse_keep;
    /* Whether the store's last generation and its partner lend their plans. */
    bool reuse_lends[2];
    /* A reader per store for the last generation's plans. */
    litryn_driver_reader reuse_reader[2];
    litryn_paragraph_start_reader reuse_starts[2];
    litryn_text_cursor reuse_text; /* The keying's place in the text. */
    size_t paragraph_first_line;
    litryn_layout_unit paragraph_indent;
    /* The paragraph's drop cap (litryn_paragraph_flow.cap_lines): its lines (zero: none), the
     * width it narrows its next lines by, where it ends, and where the first break after its word
     * may fall (SIZE_MAX until the search finds it). */
    litryn_layout_unit cap_width;
    size_t cap_end, cap_bar;
    /* Where the paragraph's first line must end (litryn_paragraph_flow.first_line_ends),
     * SIZE_MAX for anywhere; the narrowest region the caller gave, which a first line's break is
     * chosen at (litryn_paragraph_optimizer_first_lines). */
    size_t first_end;
    litryn_layout_unit narrowest;
    litryn_layout_unit tallest; /* The tallest of those. */
    /* Beside blocks, the last answers of litryn_optimizer_later_roomier, regions that leave their
     * lines the same, and of a line's search for room, regions that leave one `height` high none,
     * each with the first region after them that is another. */
    litryn_optimizer_rooms alike, shut;
    /* The paragraph's first-line indent (litryn_paragraph_flow.line_indents), signed: its first
     * line, the one from the paragraph's start, takes first_measure, those beside its drop cap
     * cap_measure, every other line body_measure (litryn_optimizer_line_measure), each the uniform
     * measure less the paragraph's indents. */
    litryn_layout_unit first_indent, first_measure, cap_measure, body_measure;
    unsigned cap_lines;
    /* The paragraph's lanes (litryn_paragraph_flow.split_lanes; zero: none): then first_measure
     * and body_measure are its lanes' (litryn_paragraph_flow.split_measures). */
    unsigned split_lanes;
    /* With spans (litryn_paragraph_flow.span_columns): the builder's own flow, whose regions,
     * region_starts, balance and first baselines are the bands made so far and the default
     * continuation past the cursor (result->bands, band_starts, band_balance), and the given
     * regions. A spanning paragraph's measure is span_measure in every region (zero: none). */
    litryn_paragraph_flow *band_flow;
    litryn_vector band_starts, band_balance, band_kinds, band_lengths;
    const unsigned char *given_kinds;
    const litryn_layout_unit *given_lengths;
    const litryn_paragraph_region *given_regions;
    litryn_paragraph_region_map given_map;
    litryn_layout_unit span_measure;
    /* The measure the indexed edge facts target: the uniform measure less this
     * paragraph's indent (its first line's for an edge from its start), or the region measure
     * of the edge being evaluated; following_measure, that of a two-line edge's second line. */
    litryn_layout_unit search_measure, following_measure;
    /* The state the last value litryn_optimizer_admit took went to: appended or merged with. */
    size_t admitted;
    litryn_optimizer_cursor cursor;
    /* `hyphenate-across` (litryn_paragraph_scoring.across): the automatic hyphens, by their
     * consumed boundary, the current paragraph may not take because a line ending at them stood
     * before a column, frame or page turn it may not end (litryn_optimizer_break). */
    size_t across_barred[LITRYN_OPTIMIZER_ACROSS_BARS];
    size_t across_count;
    /* The measure every region has, the virtual suffix too; zero where two differ. uniform_flow:
     * besides, none is shaped and no wrap blocks any, so that a paragraph set free is set. */
    litryn_layout_unit one_measure;
    /* The widest region's, and the last one's, which text past them all has: the flow's as given,
     * whatever bands are made of them (paragraph_bands.c). */
    litryn_layout_unit widest, past_measure;
    /* The paragraph being set free (PARAGRAPH_OPTIMIZATION "Free and beside"): its lines have this
     * measure wherever they stand, as if every region had it and nothing stood in any, so its
     * breaks do not depend on its placement. They are selected alone (free_breaks), and their
     * lines, the paragraph's path, are then placed (litryn_optimizer_place_path). Zero: it is set
     * beside what its lines meet, each at the measure its place leaves. */
    litryn_layout_unit free_measure;
    bool uniform_flow;
    bool selecting; /* Breaks are being selected alone. */
    /* It is a table's cell's. Where two regions' measures differ it is set free at the narrowest's
     * and stands so in every region: a row takes the same wherever it stands. */
    bool in_cell;
    /* Some region of the flow is shaped; its lines' measures differ (scaled_unequal). */
    bool shaped_flow, unequal_lines;
    /* A quarter-turned cell's paragraph (litryn_paragraph_flow.cell_measures): its lines end only
     * at its mandatory breaks, every other candidate barred (litryn_optimizer_break). */
    bool unbroken;
    /* Flow searched through the index with certified vertical metrics: unequal measures or wraps; a
     * paragraph set free keeps the uniform route. */
    bool indexed_flow;
    /* What the search of a paragraph set beside what its lines meet reads of the flow
     * (litryn_optimizer_exact_segment): its regions up to `seen`, the last one a line of it had
     * been tried in when the search began; those past it are taken for alike. From stable_region
     * on the regions seen are alike: one measure, no wrap's block, no shape. A state's future
     * depends on neither its line count nor its cursor there, so states merge, the furthest place
     * of a merged path kept. Where a line, or a merged path's, is tried past `seen` in a region
     * that is not alike, the search looks up to there and begins again: a paragraph depends on the
     * regions up to the last one reached and on nothing past it. SIZE_MAX outside such a search. */
    size_t seen, stable_region;
    /* The most footnotes can take of a region while that paragraph is placed. Where it cannot tell
     * a merged path's place (`lost`), the search begins again and merges none (`apart`). */
    litryn_layout_unit owed;
    bool lost, apart;
    /* `relaxed` merges every state of that search, wherever it stands, for one real complete path;
     * its overflow and score then bound the full search (`bounded`), which admits no state worse
     * than both, since a state's overflow and score only grow along its path. */
    bool relaxed, bounded;
    /* The pass's search without automatic hyphenation breaks (passes), which selects only where
     * its path proves every hyphenated one worse (litryn_optimizer_stands). */
    bool hyphen_free;
    bool beside; /* The last paragraph of the group was set beside what its lines meet. */
    bool limited;
    /* The cursor's region was filled by cut spacing (litryn_optimizer_flow_spacing), so its use
     * follows the trial extent until the cut stops. */
    bool limit_cut;
    litryn_u32 bound_parts;
    /* The tolerance pass (litryn_optimizer_pass, PARAGRAPH_OPTIMIZATION "Tolerance passes"). */
    unsigned pass;
    litryn_u64 bound_overflow, bound_score;
    /* The path of the paragraph set free, its breaks selected alone or a plan's: its lines in runs
     * (litryn_optimizer_found; PARAGRAPH_OPTIMIZATION "Kept lines"), and those of them that no plan
     * holds (litryn_optimizer_plan_line). Of a story without a flow, the lines its first search
     * keeps. */
    litryn_vector found, fresh;
    /* The current keep group's free paragraphs' break searches as first made
     * (litryn_optimizer_group_breaks; PARAGRAPH_OPTIMIZATION "Free breaks kept"), their paths in
     * the two vectors after it. */
    litryn_vector group_breaks, group_found, group_fresh;
    /* What the searches of the paragraph being set take from the plans it had, and keep for its
     * next ones; and the record kept of them (paragraph_record.c), one reference, which its plan's
     * body takes once saved (litryn_optimizer_reuse_save); NULL for none. */
    struct litryn_optimizer_recall *recall;
    const struct litryn_optimizer_record *record;
    /* The exact search's open starts (exact_search): each a `from`, the candidate after its
     * line's start, ascending; one whose states have all retired, or that the window of lines has
     * closed, leaves it. */
    litryn_vector starts;
    /* Balancing (litryn_optimizer_balance): with flow.balance or spans, the cursor the loop last
     * entered each paragraph with, those a walk holds left out (litryn_optimizer_entered). During a
     * trial, and as the notes' areas are filled, the balanced frame's regions [limit_first,
     * limit_end) hold limit_extent; limit_next is the least extent above it at which a test of
     * theirs that failed would pass (INT64_MAX: none), and note_cuts counts the footnotes carried
     * from one of them to the next. */
    litryn_vector entries;
    /* The flow as the caller gives it, or NULL: the request's own takes the blocks of what is
     * placed. */
    const litryn_paragraph_flow *given;
    size_t limit_first, limit_end, note_cuts;
    litryn_layout_unit limit_extent, limit_next;
    /* The table row being placed (litryn_paragraph_flow.cells): its top, first paragraph and first
     * line, the last region one of its cells began in, the first paragraph and line of its cell
     * being placed, its cells placed and those of rows above that span into it or past it
     * (litryn_optimizer_cell), at most one a column, and the first row of its keep group that
     * reaches past its region's end, by its first paragraph (SIZE_MAX: none does). `over`: the
     * region past whose end the row being placed stands (litryn_optimizer_cut), which has none for
     * it.
     * The tables this build opened (litryn_optimizer_table), and one a walk held up to its middle:
     * the last is the one being placed; the cells of their header and footer rows
     * (litryn_optimizer_again). table_redo asks for the keep group table_again to be placed
     * again: the first one a table was placed in (`tried`, that paragraph tried_table opens), or a
     * row's from its floor. What was learnt of tables so placed again
     * (litryn_optimizer_table_learnt), by their first paragraphs, holds to the build's end: a keep
     * group may have several. */
    litryn_optimizer_cursor row_top;
    litryn_vector cells, tables, learnt, again;
    litryn_optimizer_group table_again, tried;
    size_t tried_table;
    size_t row_first, row_line, row_region, cell_first, cell_line;
    size_t row_entered; /* The region the text before the row ended in. */
    /* A quarter-turned cell (litryn_paragraph_flow.cell_measures) being set: its lines stack in
     * the virtual overset suffix from its row's top (turn_top), then stand in the row's region;
     * turn_inset is its top inset, its first paragraph's space before. */
    litryn_optimizer_cursor turn_top;
    litryn_layout_unit turn_inset;
    size_t overflow_row, over;
    /* Footnotes (litryn_paragraph_flow.notes): the first paragraph of the notes' bodies (the
     * paragraph count without notes), and the cursor the text's last line left, which their
     * carries go on from. */
    size_t notes_from;
    /* What the regions that a cursor left had taken (litryn_optimizer_exit), and what adding one
     * failed with. */
    litryn_vector exits;
    litryn_result exit_status;
    /* The last of its marks and of its bodies asked for (litryn_text_notes_before). */
    litryn_blocks_place mark_near, body_near;
    litryn_optimizer_cursor text_end;
    litryn_note_measurements *notes;
    bool notes_known; /* The last generation's measurement has the lines of those not edited. */
    /* The plans of the bodies composed alone, which their places take, and what those plans claimed
     * of the last generation's, held while the text is placed; while they are composed
     * (bodies_alone), when the build saves to those, its own generation and claims
     * (litryn_optimizer_reuse_bodies). */
    litryn_plan_generation *reuse_bodies;
    litryn_vector body_claims; /* As origin_claims, made before any of the text's. */
    bool bodies_alone;
    /* With footnotes, the first line of the rows whose notes are placed together when the last
     * spanning cell among them closes (SIZE_MAX: none open). */
    size_t note_rows;
    /* What the walk places again (litryn_optimizer_edits_begin), each run with a paragraph now and
     * one in the last generation at the least. */
    litryn_edit_list edit_runs;
    litryn_edit_index edits;
    litryn_paragraph_splice splice;         /* How the build took it (litryn_optimizer_walk). */
    struct litryn_optimizer_walker *walker; /* That walk while it places; NULL outside it. */
} litryn_optimizer_builder;

/* Whether the paragraph being set has first lines of its own: a drop cap's, each narrowed by it, or
 * one whose break is forced. The lines before a mandatory break choose the measures after it, so
 * one search selects all its breaks. */
static inline bool litryn_optimizer_own_lines(const litryn_optimizer_builder *b)
{
    return b->cap_lines || b->first_end != SIZE_MAX;
}

/* What sets a line's measure in a paragraph set free: whether it is the paragraph's first, beside
 * its drop cap, or any other. */
typedef enum litryn_optimizer_line_place
{
    LITRYN_OPTIMIZER_LINE_FIRST,
    LITRYN_OPTIMIZER_LINE_BESIDE_CAP,
    LITRYN_OPTIMIZER_LINE_BODY,
    LITRYN_OPTIMIZER_LINE_PLACES
} litryn_optimizer_line_place;

/* The place of a line after `lines` others of its paragraph, whose first `own` stand beside its
 * drop cap. */
static inline litryn_optimizer_line_place litryn_optimizer_place_after(size_t own, size_t lines)
{
    return !lines        ? LITRYN_OPTIMIZER_LINE_FIRST
           : lines < own ? LITRYN_OPTIMIZER_LINE_BESIDE_CAP
                         : LITRYN_OPTIMIZER_LINE_BODY;
}

/* The place of the paragraph's line after `lines` others. */
static inline litryn_optimizer_line_place
litryn_optimizer_line_place_of(const litryn_optimizer_builder *b, size_t lines)
{
    return litryn_optimizer_place_after(b->cap_lines, lines);
}

/* What `full` leaves a line at a place: less the paragraph's indent and, for the first one, its
 * first indent, for one beside the drop cap the cap's width (LANGUAGE §4). An indent as wide leaves
 * one unit: lines stay visibly overfull. */
static inline litryn_layout_unit litryn_optimizer_place_within(const litryn_optimizer_builder *b,
                                                               litryn_layout_unit full,
                                                               litryn_optimizer_line_place place)
{
    litryn_layout_unit indent = b->paragraph_indent;
    if (place == LITRYN_OPTIMIZER_LINE_FIRST)
    {
        indent += b->first_indent; /* Never below zero: no line starts before the region. */
    }
    else if (place == LITRYN_OPTIMIZER_LINE_BESIDE_CAP && b->cap_width < INT64_MAX - indent)
    {
        indent += b->cap_width;
    }
    return full > indent ? full - indent : 1;
}

/* A line's measure at a place in the paragraph as it is set free (or in its lane, or across its
 * columns). */
static inline litryn_layout_unit litryn_optimizer_place_measure(const litryn_optimizer_builder *b,
                                                                litryn_optimizer_line_place place)
{
    return place == LITRYN_OPTIMIZER_LINE_FIRST        ? b->first_measure
           : place == LITRYN_OPTIMIZER_LINE_BESIDE_CAP ? b->cap_measure
                                                       : b->body_measure;
}

static inline litryn_layout_unit litryn_optimizer_line_measure(const litryn_optimizer_builder *b,
                                                               size_t lines)
{
    return litryn_optimizer_place_measure(b, litryn_optimizer_line_place_of(b, lines));
}

/* Whether the line after `lines` others is a first line whose end is given
 * (litryn_paragraph_flow.first_line_ends). It is composed, never read of the index: its styled text
 * may end inside its run's word at a discretionary break, which the index's prepared boundaries do
 * not join. */
static inline bool litryn_optimizer_first_given(const litryn_optimizer_builder *b, size_t lines)
{
    return !lines && b->first_end != SIZE_MAX;
}

/* Whether two states' counts of lines part their futures in a paragraph set free: where the lines
 * after one still stand beside the drop cap. */
static inline bool litryn_optimizer_counts_apart(const litryn_optimizer_builder *b, size_t x,
                                                 size_t z)
{
    return x != z && (x < b->cap_lines || z < b->cap_lines);
}

/* A keep group is to be placed from `region` on. */
static inline void litryn_optimizer_group_opens(litryn_optimizer_builder *b, size_t region)
{
    b->reached = region;
    b->asked = (litryn_paragraph_depth){.end = INT64_MIN};
}

/* A line of the keep group being placed is tried in `region`. */
static inline void litryn_optimizer_reached(litryn_optimizer_builder *b, size_t region)
{
    b->reached = region > b->reached ? region : b->reached;
}

/* Whether text that asked that far could have met a block from `top` in `region`. */
static inline bool litryn_optimizer_asked(litryn_paragraph_depth asked, size_t region,
                                          litryn_layout_unit top)
{
    return asked.region != region ? asked.region > region : asked.end > top;
}

static inline litryn_paragraph_depth litryn_optimizer_deeper(litryn_paragraph_depth a,
                                                             litryn_paragraph_depth b)
{
    return litryn_optimizer_asked(a, b.region, b.end) ? a : b;
}

/* How far one paragraph set from `start` asked, its last line `last` (NULL: it has none), tried in
 * the regions up to `reached`. Set free, its lines asked for their own places alone. */
static inline litryn_paragraph_depth
litryn_optimizer_paragraph_asked(const litryn_optimizer_cursor *start,
                                 const litryn_paragraph_flow_line *last, size_t reached,
                                 bool beside)
{
    return !last ? (litryn_paragraph_depth){start->region, start->used}
           : beside || last->region != reached
               ? (litryn_paragraph_depth){reached, INT64_MAX}
               : (litryn_paragraph_depth){reached, last->block_start + last->above + last->below};
}

/* A state at a mandatory break as a line that starts there reads it: only its totals, its count of
 * lines and its place, as at a paragraph's start. */
static inline litryn_optimizer_state litryn_optimizer_afresh(litryn_optimizer_state s)
{
    s.fitness = LITRYN_PARAGRAPH_DECENT;
    s.discretionary = false;
    s.hyphens = 0;
    s.prefix = NULL;
    return s;
}

/* The block of candidates whose number is `block`; it cannot fail. */
void litryn_optimizer_candidates_make(const litryn_optimizer_builder *, size_t block);

/* Candidate i of the part being searched. */
static inline litryn_optimizer_candidate *
litryn_optimizer_candidate_at(const litryn_optimizer_builder *b, size_t i)
{
    const litryn_optimizer_candidates *c = b->candidates;
    const size_t at = c->first + i;
    const size_t block = at / LITRYN_OPTIMIZER_CANDIDATE_BLOCK;
    if (!((const unsigned char *)c->blocks.data)[block])
    {
        litryn_optimizer_candidates_make(b, block);
    }
    return (litryn_optimizer_candidate *)c->values.data + at;
}

/* The number of the part's last candidate, a mandatory one. */
static inline size_t litryn_optimizer_candidates_last(const litryn_optimizer_builder *b)
{
    return b->candidates->count - 1;
}

/* The state a line that starts at it reads. */
static inline litryn_optimizer_state litryn_optimizer_line_from(const litryn_optimizer_builder *b,
                                                                const litryn_optimizer_state *at)
{
    return at->candidate != SIZE_MAX && litryn_optimizer_candidate_at(b, at->candidate)->mandatory
               ? litryn_optimizer_afresh(*at)
               : *at;
}

typedef struct litryn_optimizer_evaluated
{
    litryn_compose_evaluation composed;
    litryn_justification_line facts[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_paragraph_expansion_line expansion[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_paragraph_tracking_line tracking[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_line_compose_line lines[LITRYN_OPTIMIZER_EDGE_LINES];
    size_t count;
    litryn_optimizer_cursor cursor;
    litryn_paragraph_flow_line flow[LITRYN_OPTIMIZER_EDGE_LINES];
    bool usable;
    /* What a longer line may hang at the two edges of this one (width retirement), negative where
     * that is not known. */
    litryn_layout_unit hang;
    bool fast, compact_prefix;
    litryn_compose_prepared_boundary *prepared;
    litryn_paragraph_vertical certified_vertical; /* Valid on a fast single line. */
    /* A single line kept past its composition (flow_evaluate's inline_kept): its composed view is
     * gone, and certified_vertical holds the ordinary vertical callback's value for it. */
    bool vertical_kept;
} litryn_optimizer_evaluated;

/* The state that edge `e` leaves at candidate `candidate`, from `from` as its line read it (state
 * `predecessor`), before its lines are scored (litryn_optimizer_score_line). It borrows the edge's
 * prefix. */
static inline litryn_optimizer_state
litryn_optimizer_state_after(const litryn_optimizer_state *from, size_t predecessor,
                             size_t candidate, const litryn_optimizer_evaluated *e)
{
    return (litryn_optimizer_state){.predecessor = predecessor,
                                    .candidate = candidate,
                                    .score = from->score,
                                    .parts = from->parts,
                                    .overflow = from->overflow,
                                    .automatic = from->automatic,
                                    .discretionaries = from->discretionaries,
                                    .lines = from->lines,
                                    .fitness = from->fitness,
                                    .discretionary = from->discretionary,
                                    .hyphens = from->hyphens,
                                    .prefix = e->composed.prefix,
                                    .record_count = e->count,
                                    .fast_records = e->fast,
                                    .prepared = e->prepared};
}

/* A line that takes the spacing ranges: a soft line, or a last or forced one its paragraph
 * justifies too (`full-justify`; justification_internal.c's line_justified). */
static inline bool litryn_optimizer_adjusted(const litryn_optimizer_builder *b,
                                             const litryn_line_compose_line *line)
{
    return line->end == LITRYN_LINEFLOW_SOFT_WRAP ||
           (b->request->justify_last && !b->request->start_aligned && line->display_length);
}

/* A search of the part of its paragraph's candidates taken, entered with the totals of the state
 * given and left with those of its selection. */
typedef litryn_result (*litryn_optimizer_segment_fn)(litryn_optimizer_builder *,
                                                     litryn_optimizer_state *,
                                                     litryn_paragraph_optimizer_paragraph *);
litryn_result
litryn_optimizer_build_common(litryn_allocator, const litryn_paragraph_optimizer_request *,
                              const litryn_paragraph_interactive_options *, bool,
                              litryn_optimizer_segment_fn, litryn_paragraph_optimizer_report *,
                              litryn_paragraph_first_line *first_lines, size_t first_line_count,
                              litryn_paragraph_unbroken *unbroken);
/* A line as a search measures it: from byte `from`, after the state `previous`, to candidate
 * `c`. */
typedef litryn_result litryn_optimizer_line_fn(litryn_optimizer_builder *,
                                               litryn_optimizer_candidate *c, size_t from,
                                               const litryn_optimizer_state *previous,
                                               litryn_optimizer_evaluated *);

/* Whether a line may not end at a candidate, and whether knowing it took measuring another line,
 * which replaces the evaluator's last composition. */
typedef struct litryn_optimizer_bar
{
    bool barred, measured;
} litryn_optimizer_bar;

/* The part of litryn_optimizer_break that is one for all automatic hyphens: a state that no line
 * may leave for any of them. */
static inline bool litryn_optimizer_hyphens_barred(const litryn_optimizer_builder *b,
                                                   const litryn_optimizer_state *previous)
{
    const litryn_u32 limit = b->request->scoring.hyphenate_limit;
    return b->hyphen_free || (limit && previous->hyphens >= limit);
}

/* The parts of litryn_optimizer_break few paragraphs have: a drop cap, and a hyphenate zone. */
bool litryn_optimizer_cap_barred(litryn_optimizer_builder *, const litryn_optimizer_candidate *);
litryn_result litryn_optimizer_zone_barred(litryn_optimizer_builder *, size_t ci, size_t from,
                                           const litryn_optimizer_state *previous,
                                           litryn_optimizer_line_fn *, litryn_optimizer_bar *);

/* Whether a line from byte `from`, after the state `previous`, may end at candidate `ci` at all,
 * where `line` measures the search's lines (LANGUAGE §4, §6). Every search asks here, and nowhere
 * else is it decided. */
static inline litryn_result litryn_optimizer_break(litryn_optimizer_builder *b, size_t ci,
                                                   size_t from,
                                                   const litryn_optimizer_state *previous,
                                                   litryn_optimizer_line_fn *line,
                                                   litryn_optimizer_bar *out)
{
    const litryn_optimizer_candidate *c = litryn_optimizer_candidate_at(b, ci);
    *out = (litryn_optimizer_bar){0};
    /* The text that the last line's break reshaped ends past here. */
    out->barred =
        previous->prefix && litryn_compose_prefix_end(previous->prefix) > c->line.visible_end;
    /* A first line whose end is given ends there only. */
    out->barred |= litryn_optimizer_first_given(b, previous->lines) &&
                   c->line.consumed_boundary != b->first_end;
    if (c->mandatory || out->barred)
    {
        return LITRYN_OK;
    }
    out->barred = b->unbroken || (b->cap_lines && litryn_optimizer_cap_barred(b, c));
    if (out->barred || c->line.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
    {
        return LITRYN_OK;
    }
    out->barred = litryn_optimizer_hyphens_barred(b, previous);
    for (size_t i = 0; i < b->across_count; ++i)
    {
        out->barred |= b->across_barred[i] == c->line.consumed_boundary;
    }
    return out->barred || b->request->scoring.hyphenate_zone <= 0
               ? LITRYN_OK
               : litryn_optimizer_zone_barred(b, ci, from, previous, line, out);
}

/* Whether a path with these totals may set its segment, entered at `entry`: always, but in the
 * search without automatic hyphenation breaks (passes). Every hyphenated path adds at least the
 * penalty's square to the entry's score and no less overflow, so there a path below both is the
 * full search's best and any other proves nothing. Totals only grow along a path: a state that does
 * not stand leads to none that does. */
static inline bool litryn_optimizer_stands(const litryn_optimizer_builder *b,
                                           const litryn_optimizer_state *entry, litryn_u64 score,
                                           litryn_u64 overflow)
{
    const litryn_u64 penalty = b->request->scoring.automatic_hyphenation_penalty;
    return !b->hyphen_free || (overflow == entry->overflow && score >= entry->score &&
                               score - entry->score < penalty * penalty);
}

litryn_result litryn_optimizer_exact_segment(litryn_optimizer_builder *, litryn_optimizer_state *,
                                             litryn_paragraph_optimizer_paragraph *);

/* An end of a line whose others are measured too, as a litryn_optimizer_line_fn: `head` holds what
 * its start says of all of them. */
typedef litryn_result litryn_optimizer_end_fn(litryn_optimizer_builder *,
                                              litryn_optimizer_candidate *c, size_t from,
                                              const litryn_optimizer_state *previous, void *head,
                                              litryn_optimizer_evaluated *);

/* What choosing a line's end read: whether there is one, the last candidate it looked at and the
 * greatest totals it compared. */
typedef struct litryn_optimizer_looked
{
    bool found;
    size_t last;
    litryn_u64 most_score, most_overflow;
} litryn_optimizer_looked;

/* The line composer's next line (PARAGRAPH_OPTIMIZATION "Line by line"), from byte `start` after
 * the last state: of its ends at candidates `first` to `last` the best by itself, whatever may
 * follow, its state then the last. They are looked at in order, up to one that overflows by more
 * than the best does and a line's widest measure besides: to be better, a later one's text would
 * have to be narrower than nothing by that much. */
litryn_result litryn_optimizer_next_line(litryn_optimizer_builder *, size_t first, size_t last,
                                         size_t start, litryn_optimizer_line_fn *,
                                         litryn_optimizer_end_fn *, void *head,
                                         litryn_optimizer_looked *);
void litryn_optimizer_clear_states(litryn_optimizer_builder *);
litryn_result litryn_optimizer_candidates_init(litryn_optimizer_candidates *, litryn_allocator);
void litryn_optimizer_candidates_destroy(litryn_optimizer_candidates *);
/* Numbers the paragraph's candidates, if they are not yet; none is made, nor taken as a part. */
litryn_result litryn_optimizer_candidates_begin(litryn_optimizer_builder *, size_t paragraph);
/* Takes those from the paragraph's `first` on, its first one or the one after a mandatory one, to
 * the next mandatory one or, `whole`, to its last. */
void litryn_optimizer_candidates_part(litryn_optimizer_builder *, size_t first, bool whole);
/* The paragraph's first candidate in the part, from one mandatory one to the next, that byte `at`
 * of its text is in; one right behind a mandatory one is in the part that begins there. */
size_t litryn_optimizer_candidates_in(const litryn_optimizer_builder *, size_t at);
/* The part's have no states now. */
void litryn_optimizer_candidates_forget(litryn_optimizer_builder *);
/* The first mandatory one from candidate i on. */
size_t litryn_optimizer_candidates_mandatory(const litryn_optimizer_builder *, size_t i);
/* Whether one of candidates [first, last] is an automatic hyphen. */
bool litryn_optimizer_candidates_hyphened(const litryn_optimizer_builder *, size_t first,
                                          size_t last);
/* The first of the candidates up to i whose rows, i's and those before it, hold nothing but
 * breaks that need no reshaping, none at a soft hyphen or before the paragraph's end a hard one:
 * told by the rows' marks. i itself where its own holds another. */
size_t litryn_optimizer_candidates_plain(const litryn_optimizer_builder *, size_t i);
/* The window of lines (PARAGRAPH_OPTIMIZATION "Window of lines"): where width retirement does
 * not bound a start's lines (protrusion, a search repeated without it), a start stays open while
 * its best state's line count is within this many lines of the latest reached break's. */
#define LITRYN_OPTIMIZER_LINE_WINDOW ((size_t)8)
/* Placements at a break are kept apart within this many lines of its best state's line count, */
#define LITRYN_OPTIMIZER_PLACEMENT_LINES ((size_t)32)
/* and of those alike but for where in one region they stand, this many, the best. */
#define LITRYN_OPTIMIZER_PLACEMENTS ((size_t)8)
/* Set a finished destination's best_lines from its states (unchanged without states). */
void litryn_optimizer_line_window_mark(const litryn_optimizer_builder *,
                                       litryn_optimizer_candidate *);

/* Whether `lines` lies at most `window` lines below `frontier`. */
static inline bool litryn_optimizer_line_window_open(size_t lines, size_t frontier, size_t window)
{
    return lines >= frontier || frontier - lines <= window;
}

/* What keeps a uniform search from taking a line from every start to every later break. */
typedef enum litryn_optimizer_bound
{
    LITRYN_OPTIMIZER_COMPLETE = 0, /* Nothing: every line that may be set is read. */
    LITRYN_OPTIMIZER_WINDOWED,     /* The window of lines. */
    /* Width retirement (PARAGRAPH_OPTIMIZATION): at the breaks a longer line gains by passing, */
    LITRYN_OPTIMIZER_GAINING,
    LITRYN_OPTIMIZER_RETIRING /* and at those where it may fall short as well. */
} litryn_optimizer_bound;

/* Drop a finished destination's placements whose line counts lie more than the window of lines
 * from its best state's, where its search keeps placements apart. */
void litryn_optimizer_line_window_cap(litryn_optimizer_builder *, litryn_optimizer_candidate *);
/* Whether input paragraph pi is composed line by line (litryn_paragraph_flow.line_oriented). */
bool litryn_optimizer_line_oriented(const litryn_optimizer_builder *, size_t pi);
litryn_result litryn_optimizer_admit(litryn_optimizer_builder *, litryn_optimizer_candidate *,
                                     const litryn_optimizer_state *);

/* The tolerance passes, in the order a segment is searched in them (PARAGRAPH_OPTIMIZATION
 * "Tolerance passes"): edges whose lines are all WITHIN tolerance, then WIDENED ones too, then
 * every edge. The first that reaches the segment's end selects; a paragraph reports its number. */
typedef enum litryn_optimizer_pass
{
    LITRYN_OPTIMIZER_PASS_WITHIN = 1,
    LITRYN_OPTIMIZER_PASS_WIDENED,
    LITRYN_OPTIMIZER_PASS_ANY
} litryn_optimizer_pass;

/* Whether the builder's pass admits a scored edge (builder.pass); a refusal is counted. */
bool litryn_optimizer_tolerated(litryn_optimizer_builder *, const litryn_optimizer_state *);
/* Put one finished destination's states in value order; see "Dynamic program". */
void litryn_optimizer_order_states(litryn_optimizer_builder *, litryn_optimizer_candidate *);
litryn_result litryn_optimizer_evaluate(litryn_optimizer_builder *,
                                        const litryn_optimizer_candidate *, size_t,
                                        const litryn_compose_prefix *, size_t line_ordinal,
                                        litryn_optimizer_evaluated *);
/* A candidate's line from byte `start` at a measure, its following line's at `following`; the
 * line is number `line_in_paragraph` of its paragraph (litryn_optical_fitting_request). */
litryn_result litryn_optimizer_evaluate_measure(litryn_optimizer_builder *,
                                                const litryn_optimizer_candidate *, size_t start,
                                                const litryn_compose_prefix *, litryn_layout_unit,
                                                litryn_layout_unit following,
                                                size_t line_in_paragraph,
                                                litryn_optimizer_evaluated *);
litryn_result litryn_optimizer_flow_spacing(litryn_optimizer_builder *, litryn_layout_unit);
litryn_result litryn_optimizer_flow_before(litryn_optimizer_builder *, size_t);
/* The first region from `region` on that a break of `kind` may start (litryn_paragraph_flow_break):
 * any for the next column's, else one that starts the frame or page it asks for; their count for
 * none. */
size_t litryn_optimizer_break_region(const litryn_paragraph_flow *, unsigned kind, size_t region);
/* The cursor past paragraph pi's break. A break the position already satisfies does nothing
 * (LANGUAGE §7): nothing is set yet in a region that starts the column, frame or page it asks
 * for. */
void litryn_optimizer_past_break(litryn_optimizer_builder *, size_t pi);
/* Past a full region to the next one's top. */
void litryn_optimizer_along_full(litryn_optimizer_builder *, litryn_optimizer_cursor *);
void litryn_optimizer_skip_full(litryn_optimizer_builder *, litryn_optimizer_cursor *);

/* Whether `height` more fits in a region from `used`; always in the virtual overset suffix. */
/* What a paragraph is placed again with. A widow cut (LANGUAGE §6 `widows`): its line `line` (from
 * its first) starts region `region` at the least, so the region before it ends early and the last
 * run keeps its lines; `line` SIZE_MAX for none. `notes`: the region where its keep group's
 * footnotes give way to the lines that must share it, SIZE_MAX for none: the lines stand without
 * them, and as many of them as fit follow once the column may end. The others are what its keep
 * group gave up where it opened a region, which no later one could honour either
 * (litryn_optimizer_group_gives): `parts`, that it keeps the next paragraph with it; `split`, that
 * its drop cap's lines stand in one region; `bare`, of the row it opens, that its table's header
 * and footer rows stand again in that part; `over`, the region past whose end its table's row
 * stands, SIZE_MAX for none. `tried`: of a keep group's first paragraph, that the group was placed
 * in the region after its own too, which did not hold it (litryn_optimizer_table_gives). */
typedef struct litryn_optimizer_cut
{
    size_t line, region, notes, over;
    bool parts, split, bare, tried;
} litryn_optimizer_cut;

#define LITRYN_OPTIMIZER_UNCUT \
    ((litryn_optimizer_cut){.line = SIZE_MAX, .notes = SIZE_MAX, .over = SIZE_MAX})

static inline bool litryn_optimizer_same_cut(const litryn_optimizer_cut *a,
                                             const litryn_optimizer_cut *b)
{
    return a->line == b->line && a->region == b->region && a->notes == b->notes &&
           a->over == b->over && a->parts == b->parts && a->split == b->split &&
           a->bare == b->bare && a->tried == b->tried;
}

static inline bool litryn_optimizer_uncut(const litryn_optimizer_cut *a)
{
    return litryn_optimizer_same_cut(
        a, &(litryn_optimizer_cut){.line = SIZE_MAX, .notes = SIZE_MAX, .over = SIZE_MAX});
}

/* A plan's; and a held paragraph's, its plan's. */
const litryn_optimizer_cut *litryn_optimizer_plan_cut(const struct litryn_optimizer_plan *);

litryn_optimizer_cut litryn_optimizer_held_cut(const litryn_optimizer_builder *, size_t paragraph);

/* What placing did to a paragraph: the region its keep group was moved on to, its floor (zero: it
 * was not), for `reason` at paragraph `cause`, and what it is placed again with. */
typedef struct litryn_optimizer_moved
{
    size_t paragraph, floor, cause;
    litryn_paragraph_keep_reason reason;
    litryn_optimizer_cut cut;
} litryn_optimizer_moved;

/* Paragraph pi's, NULL for one neither moved on nor cut. */
const litryn_optimizer_moved *litryn_optimizer_moved_of(const litryn_optimizer_builder *,
                                                        size_t pi);
/* Paragraph pi's, to be written before any other is made. */
litryn_result litryn_optimizer_moved_make(litryn_optimizer_builder *, size_t pi,
                                          litryn_optimizer_moved **out);
/* Those of paragraphs [from, past) go: these are to be set as if they never were. */
void litryn_optimizer_moved_drop(litryn_optimizer_builder *, size_t from, size_t past);

/* The region paragraph pi starts in at the least: the flow's (start_regions), or a later one its
 * keep group was moved on to. */
static inline size_t litryn_optimizer_floor(const litryn_optimizer_builder *b, size_t pi)
{
    const size_t given = b->given ? litryn_paragraph_flow_start_region(b->given, pi) : 0;
    const litryn_optimizer_moved *moved = litryn_optimizer_moved_of(b, pi);
    return moved && moved->floor > given ? moved->floor : given;
}

/* A fresh group's explanation is a property of this placement. The
 * same plan can be put at the same floor for a different reason. */
static inline litryn_paragraph_move litryn_optimizer_move(const litryn_optimizer_builder *b,
                                                          size_t pi)
{
    const litryn_optimizer_moved *moved = litryn_optimizer_moved_of(b, pi);
    return moved && moved->reason ? (litryn_paragraph_move){.reason = (unsigned)moved->reason,
                                                            .distance = moved->cause - pi}
                                  : (litryn_paragraph_move){0};
}

/* The paragraph's as it is placed, or as it was held. */
static inline litryn_optimizer_cut litryn_optimizer_cut_of(const litryn_optimizer_builder *b,
                                                           size_t paragraph)
{
    size_t slot;
    if (litryn_plan_ranges_held(&b->result->held_paragraphs, paragraph, &slot))
    {
        return litryn_optimizer_held_cut(b, paragraph);
    }
    const litryn_optimizer_moved *moved = litryn_optimizer_moved_of(b, paragraph);
    return moved ? moved->cut : LITRYN_OPTIMIZER_UNCUT;
}

/* Where the paragraph's line stands in `region` with nothing above it: a first line below its box's
 * top inset (kept_before), where the region holds that. */
litryn_layout_unit litryn_optimizer_line_top(const litryn_optimizer_builder *, size_t paragraph,
                                             size_t line, size_t region);
/* That line goes on to the next region's top; or past a full region, as litryn_optimizer_skip_full
 * does. */
void litryn_optimizer_line_on(litryn_optimizer_builder *, size_t paragraph, size_t line,
                              litryn_optimizer_cursor *);
void litryn_optimizer_line_skip(litryn_optimizer_builder *, size_t paragraph, size_t line,
                                litryn_optimizer_cursor *);
/* Move `cursor` to the region the paragraph's widow cut asks before its line `line`. */
void litryn_optimizer_cut_cursor(litryn_optimizer_builder *, size_t paragraph, size_t line,
                                 litryn_optimizer_cursor *cursor);
/* Whether region `region` holds `lines` lines `height` high from its top: a path frame's one. */
bool litryn_optimizer_region_holds(const litryn_optimizer_builder *, size_t region, size_t lines,
                                   litryn_layout_unit height);
bool litryn_optimizer_fits(litryn_optimizer_builder *, size_t region, litryn_layout_unit used,
                           litryn_layout_unit height);
/* The extent of a region added past them all: that of the columns `region` is in, a band's from
 * their top. */
litryn_layout_unit litryn_optimizer_added_extent(const litryn_optimizer_builder *, size_t region);
/* Whether a region after `region`, or one added past them all, is `need` high: what does not fit
 * in `region` goes on to it, and stands past the end of `region` where none is. */
bool litryn_optimizer_later_holds(const litryn_optimizer_builder *, size_t region,
                                  litryn_layout_unit need);
/* The first keep rule paragraphs [first, last] break as placed, and the paragraph breaking it;
 * for a widow, the cut that mends it (cut->line SIZE_MAX: none, the group moves on). An orphans
 * or widows rule the lines cannot keep is recorded on its paragraph (unkept) and broken by none. */
litryn_paragraph_keep_reason litryn_optimizer_keep_violation(litryn_optimizer_builder *,
                                                             size_t first, size_t last,
                                                             size_t *cause,
                                                             litryn_optimizer_cut *cut);
/* Sets a split paragraph's lines [first, end) in its lanes from the cursor, which then stands
 * below them (litryn_paragraph_flow.split_lanes); every fit is tested as litryn_optimizer_fits. */
litryn_result litryn_optimizer_place_lanes(litryn_optimizer_builder *, unsigned lanes, size_t from,
                                           size_t to);
/* The height of line `line` of those a caller speaks of, counted from their first. */
typedef litryn_layout_unit (*litryn_optimizer_line_height_fn)(void *user, size_t line);
/* Of the lines set in this build from `user` on, a litryn_paragraph_optimizer_line of them. */
litryn_layout_unit litryn_optimizer_fresh_height(void *user, size_t line);
/* The least height whose `lanes` hold `count` lines, each lane taking lines while they fit; the
 * lanes so filled reach it exactly. */
litryn_result litryn_optimizer_least_band(litryn_optimizer_line_height_fn, void *user, size_t count,
                                          unsigned lanes, litryn_layout_unit *);
/* What a paragraph of `lines` lines takes below its last one where it is shorter than its drop cap,
 * whose lines stand in one region (LANGUAGE §4). */
litryn_result litryn_optimizer_cap_rest(const litryn_paragraph_flow *, size_t pi, size_t lines,
                                        litryn_layout_unit *rest);
/* Whether paragraph pi's keep group goes on with the next one. */
bool litryn_optimizer_kept_on(const litryn_optimizer_builder *, size_t pi);
/* Whether paragraph pi may part below its line `lines` (from one), `run` of whose lines stand in
 * the column: by its `orphans` and `widows`, below its drop cap's lines and those the paragraph
 * before it keeps with it. */
bool litryn_optimizer_may_part(const litryn_optimizer_builder *, size_t pi, size_t lines,
                               size_t run);
/* Footnotes (litryn_paragraph_flow.notes, paragraph_notes.c). A line's claim; whether the
 * line fits with it; placing its notes after the line; the next region, its carried note lines
 * placed first; and, after the paragraph loop, the regions after the text's last, where its carries
 * go on. */
litryn_result litryn_optimizer_notes_begin(litryn_optimizer_builder *);
/* First mark at or past a logical byte, or the notes' count. */
size_t litryn_optimizer_note_lower_bound(litryn_optimizer_builder *, size_t start);
/* Whether a note's body begins with the paragraph: each is set from the virtual suffix's top. */
bool litryn_optimizer_body_begins(litryn_optimizer_builder *, size_t paragraph);
/* The claim of the text: the last note's lines as its keeps ask, or, not `kept`, as few as are
 * placed as one; none of them where its keep group's notes give way (notes_yield). */
void litryn_optimizer_note_claimed(litryn_optimizer_builder *, const litryn_optimizer_cursor *,
                                   const litryn_note_text *, bool kept, litryn_note_claim *);
/* Whether the text, `height` high from `top` in the cursor's region, fits there with its notes.
 * `alone`: where none of the text stands above it there, what it takes of a region from its top,
 * and negative where some does. Its notes' keeps give way in a region less than twice as high as
 * they ask for, and where it opens its region: moving on gains nothing. There its claim is cut too,
 * unless a region after it, up to the next frame's or page's first, holds it whole; and text that
 * neither its region nor a later one holds stands there all the same (litryn_note_claim.over). */
litryn_result litryn_optimizer_note_fits(litryn_optimizer_builder *,
                                         const litryn_optimizer_cursor *, const litryn_note_text *,
                                         litryn_layout_unit top, litryn_layout_unit height,
                                         litryn_layout_unit alone, litryn_note_claim *, bool *fits);
/* The text was placed with its foot at the cursor: its claim's notes stand below it, and the rest
 * of the last of them follows, at once or once a line is placed after which the column may end. */
void litryn_optimizer_note_place(litryn_optimizer_builder *, litryn_optimizer_cursor *,
                                 const litryn_note_text *, const litryn_note_claim *);
/* Whether the footnotes of a keep group, whose paragraphs up to `last` cannot stand where they were
 * placed, give way there from now on (litryn_optimizer_cut): it opens its region, with no carried
 * notes to wait for, and no region after it, up to the next frame's or page's first, holds what
 * must share a column with what its notes ask. */
litryn_result litryn_optimizer_notes_yield(litryn_optimizer_builder *,
                                           const litryn_optimizer_group *, size_t last,
                                           bool *yields);
/* Whether that is not known yet: a region after it holds what is placed of the group, and more of
 * it follows. */
bool litryn_optimizer_notes_wait(litryn_optimizer_builder *, const litryn_optimizer_group *,
                                 size_t last);
/* The most any region's area holds, its gap included, while lines from `c` up to the logical
 * byte `end` are placed: the lines owed at c and those of every note marked before `end`, with
 * the gap (zero without footnotes, INT64_MAX past the unit's range); c's own region's area may
 * hold c->area more. */
litryn_layout_unit litryn_optimizer_note_bound(litryn_optimizer_builder *,
                                               const litryn_optimizer_cursor *, size_t end);
void litryn_optimizer_next_region(litryn_optimizer_builder *, litryn_optimizer_cursor *);
litryn_result litryn_optimizer_notes_finish(litryn_optimizer_builder *);

/* With footnotes, a region that a cursor left: `placed` note lines stood in it and in those before
 * it. The cursor's `exit` is that of the last region it left, plus one, and an exit's `before` that
 * of the region before, so that every path of a search has its own regions' without a copy; paths
 * that part from one exit and say the same have the same ones. */
typedef struct litryn_optimizer_exit
{
    size_t placed, before;
} litryn_optimizer_exit;

/* How many note lines stood as the cursor left each of the regions [first, end), up to its own. */
litryn_result litryn_optimizer_exits(const litryn_optimizer_builder *,
                                     const litryn_optimizer_cursor *, size_t first, size_t end,
                                     size_t *placed);
/* How many of the regions [first, its own) it left from the first on at which other than `base`
 * stood. */
litryn_result litryn_optimizer_exits_count(const litryn_optimizer_builder *,
                                           const litryn_optimizer_cursor *, size_t first,
                                           size_t base, size_t *count);
/* `to` went on from `from` as a plan says: `placed` more note lines than there (modular) stood as
 * it left each of the last `count` regions between them, and none more in those before. */
void litryn_optimizer_exits_as(litryn_optimizer_builder *, const litryn_optimizer_cursor *from,
                               const size_t *placed, size_t count, litryn_optimizer_cursor *to);
/* What the footnotes take of a region of the run placed last, up to the cursor's, each of whose
 * paragraphs reaching into it this build placed. */
litryn_result litryn_optimizer_area_height(const litryn_optimizer_builder *, size_t region,
                                           litryn_layout_unit *);
/* How many of the text's footnotes' lines stand in the regions of the result up to `region`. */
size_t litryn_optimizer_taken_by(litryn_paragraph_line_reader *, size_t region);
/* How many more note lines than where the plan's paragraph starts stood as its text left the `on`th
 * region after its first (both modular: its table's row may have gone past some before). */
size_t litryn_optimizer_plan_exit(const struct litryn_optimizer_plan *, size_t on);
/* How many paragraphs of the generation a build goes on from are the text's: its notes' bodies come
 * after them. */
size_t litryn_optimizer_reuse_texts(const litryn_optimizer_builder *);

/* The rule of the paragraph being set, pi. None for a cell's in a table's header or footer row,
 * which stands whole in a region, and in each with the same lines. */
static inline litryn_optimizer_across litryn_optimizer_across_of(const litryn_optimizer_builder *b,
                                                                 size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_optimizer_across a = {0};
    if (f && b->request->scoring.across &&
        litryn_paragraph_flow_row_role(f, pi) == LITRYN_FLOW_ROW_BODY)
    {
        a.bars = b->request->scoring.across;
        const litryn_paragraph_keep keep = litryn_paragraph_flow_keep(f, pi);
        a.before = keep.minimum_before;
        a.after = keep.minimum_after;
    }
    return a;
}

static inline bool litryn_optimizer_same_across(const litryn_optimizer_across *a,
                                                const litryn_optimizer_across *b)
{
    return a->bars == b->bars && a->before == b->before && a->after == b->after;
}

/* A region's measure, past them all the last one's (litryn_optimizer_builder.past_measure). */
static inline litryn_layout_unit litryn_optimizer_measure_at(const litryn_optimizer_builder *b,
                                                             size_t region)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return region < f->region_count ? litryn_paragraph_flow_region(f, region).measure
                                    : b->past_measure;
}

/* The measure the notes' bodies are set at, wherever their areas stand. */
static inline litryn_layout_unit litryn_optimizer_body_measure(const litryn_optimizer_builder *b)
{
    const litryn_layout_unit measure = b->request->flow->note_measure;
    return measure ? measure : b->past_measure;
}

/* Whether a paragraph set free (litryn_optimizer_builder.free_measure) stands as set, a line of it
 * in the band [top, top + height) of `region`: the region has that measure, and there all of it. */
bool litryn_optimizer_line_free(const litryn_optimizer_builder *, size_t region,
                                litryn_layout_unit top, litryn_layout_unit height);
/* Down to where lines from `from` on in `region` meet no wrap's block: none do in a shaped region,
 * all do past the last. */
litryn_layout_unit litryn_optimizer_free_to(const litryn_optimizer_builder *, size_t region,
                                            litryn_layout_unit from);
/* Whether a region after `region` might hold what this one, from its top, does not: a taller one,
 * or, where blocks or an outline take room of it, one they take other room of. */
bool litryn_optimizer_later_roomier(litryn_optimizer_builder *, size_t region);
/* Whether a line set beside its regions' blocks stands over one, no region from its own on leaving
 * it room anywhere. */
bool litryn_optimizer_line_over(const litryn_optimizer_builder *,
                                const litryn_paragraph_flow_line *);
/* The footnotes' bodies composed alone from paragraph `first` on, past those composed so before,
 * save their plans apart, up to its end's call. In its place each one takes its plan. */
litryn_result litryn_optimizer_reuse_bodies(litryn_optimizer_builder *, size_t first);
void litryn_optimizer_reuse_bodies_end(litryn_optimizer_builder *);
/* The bodies' lines are measured before the text is placed, their paragraphs in order. Those that
 * no edit of the last generation's touched have the lines it measured, where the edits may be
 * taken: all of them, where none is touched, its own measurement (*lent). */
litryn_result litryn_note_measurements_begin(litryn_optimizer_builder *, bool *lent);
/* The notes from the one that the bodies' paragraph `pi` begins, up to paragraph *past, are added
 * as they were measured (*kept), or are to be composed: those an edit made a paragraph of, or took
 * one from. */
litryn_result litryn_note_measurements_keep(litryn_optimizer_builder *, size_t pi, size_t *past,
                                            bool *kept);
/* The `lines` lines of the bodies' paragraph `pi`, the next one. */
litryn_result litryn_note_measurements_add(litryn_optimizer_builder *, size_t pi, size_t lines,
                                           litryn_note_line_fn, void *user);
/* Every paragraph is measured. Where nothing is other than it was, the last measurement again. */
litryn_result litryn_note_measurements_end(litryn_optimizer_builder *);
bool litryn_note_measurements_equal(const litryn_note_measurements *,
                                    const litryn_note_measurements *);
void litryn_note_measurements_drop(litryn_note_measurements *);
/* Whether the `j`th note of one measurement has the lines of the `k`th of the other; and whether
 * the lines owed at a cursor of one are those owed at one of the other, whatever their numbers
 * (NULL: a text without notes). */
bool litryn_note_alike(const litryn_note_measurements *, size_t j, const litryn_note_measurements *,
                       size_t k);
bool litryn_note_owed_alike(const litryn_note_measurements *, const litryn_optimizer_cursor *,
                            const litryn_note_measurements *, const litryn_optimizer_cursor *);
/* Where each note's body starts: the virtual suffix's top, every note line of the text placed. */
litryn_optimizer_cursor litryn_optimizer_body_top(const litryn_optimizer_builder *);
/* The cursor as its region, at whose top it stands, was entered: the notes that fill its area are
 * owed again. */
litryn_optimizer_cursor litryn_optimizer_notes_before(const litryn_optimizer_builder *,
                                                      const litryn_optimizer_cursor *);
/* The lines of the bodies' paragraphs that were just composed alone, measured. */
litryn_result litryn_optimizer_bodies_measure(litryn_optimizer_builder *);
/* The extent of a region (a balancing trial's for a balanced one). */
litryn_layout_unit litryn_optimizer_region_extent(const litryn_optimizer_builder *, size_t region);
/* The text's runs (result->bands): the flow's, checked, and the first of them open; again so once
 * others were made. */
litryn_result litryn_optimizer_bands_begin(litryn_optimizer_builder *);
litryn_result litryn_optimizer_bands_reset(litryn_optimizer_builder *);
/* Whether paragraphs pi and pi + 1 are of one span class: a keep group never crosses a change. */
bool litryn_optimizer_same_band(const litryn_optimizer_builder *, size_t pi);
/* Whether paragraph pi goes on in the run placed last, from the cursor: one of another span class
 * than the band that holds that opens its own. */
bool litryn_optimizer_run_takes(litryn_optimizer_builder *, size_t pi);
/* The run placed last closes before paragraph pi, unless it has, and pi's opens below it. */
litryn_result litryn_optimizer_run_next(litryn_optimizer_builder *, size_t pi);
/* The regions [*first, *end) of the band of columns whose lines a run that ends at the cursor
 * closes; false for none. */
bool litryn_optimizer_run_ends_in(litryn_optimizer_builder *, size_t *first, size_t *end);
/* The run placed last says itself what its regions from `from` up to the cursor's had taken as they
 * were left (litryn_optimizer_run.leaves). */
litryn_result litryn_optimizer_run_leaves(litryn_optimizer_builder *, size_t from,
                                          const litryn_optimizer_cursor *);
/* The notes owed as the first region of `run`, one of these, is entered, from the region before
 * that one (SIZE_MAX before the text's first). */
litryn_optimizer_cursor litryn_optimizer_run_enters(const litryn_optimizer_bands *,
                                                    const litryn_optimizer_run *run);

/* How much further on (modular) what stands as it stood is numbered now: its paragraphs, their
 * lines, and the note lines. */
typedef struct litryn_optimizer_shift
{
    size_t paragraphs, lines, notes;
} litryn_optimizer_shift;

/* The run placed last ends where run k of `was` ended and as it did. */
litryn_result litryn_optimizer_run_ends_as(litryn_optimizer_builder *,
                                           const litryn_optimizer_bands *was, size_t k,
                                           const litryn_optimizer_shift *);
/* Runs [k, end) of `was` follow it, each where it opened and, but the last, as it ended. */
litryn_result litryn_optimizer_runs_as(litryn_optimizer_builder *,
                                       const litryn_optimizer_bands *was, size_t k, size_t end,
                                       const litryn_optimizer_shift *);
/* Whether a region's top is no column, frame or page top: a span band below another band. */
bool litryn_optimizer_inner_top(const litryn_optimizer_builder *, size_t region);
/* A region's top below its frame's columns' top: a span band's top within its frame, else 0. */
litryn_layout_unit litryn_optimizer_region_origin(const litryn_optimizer_builder *, size_t region);
/* Where line `line` of paragraph `paragraph`, of extents `v` about its baseline, stands in a
 * region from `used`: at a region's top by its first baseline (litryn_paragraph_flow.first_kinds,
 * first_floors), which may stand it higher or lower; on the baseline grid when it is aligned
 * (litryn_paragraph_flow.grid_align); else at `used`. Never above `used` by more than
 * LITRYN_LAYOUT_GRID_TOLERANCE but at a region's top. */
litryn_result litryn_optimizer_grid_top(const litryn_optimizer_builder *, size_t paragraph,
                                        size_t line, size_t region, litryn_layout_unit used,
                                        litryn_paragraph_vertical, litryn_layout_unit *top);
/* The regions [*first, *end) of the frame holding the last line, where that balances
 * (litryn_paragraph_flow.balance) and has columns to. */
bool litryn_optimizer_balances(const litryn_optimizer_builder *, size_t *first, size_t *end);
/* The run placed last ends in the columns [first, end), a band's or a frame's, every paragraph with
 * a line in them placed by this build: balances them, or leaves every line where it is. *extent
 * is the height they end at then, or zero. */
litryn_result litryn_optimizer_balance(litryn_optimizer_builder *, size_t first, size_t end,
                                       litryn_layout_unit *extent);

/* The cursor the loop entered paragraph pi with, one of those this build placed last. */
static inline const litryn_optimizer_cursor *
litryn_optimizer_entered(const litryn_optimizer_builder *b, size_t pi)
{
    return (const litryn_optimizer_cursor *)b->entries.data +
           (pi - b->result->held_paragraphs.held);
}

/* The flow's own objects (paragraph_objects.c), `flow` the builder's own copy of it. */
litryn_result litryn_optimizer_objects_begin(litryn_optimizer_builder *,
                                             litryn_paragraph_flow *flow);
void litryn_optimizer_objects_end(litryn_optimizer_builder *);
/* The generation `r` has the result's. */
litryn_result litryn_optimizer_objects_keep(const litryn_optimizer_builder *,
                                            litryn_plan_generation *r);
/* The keep group from `group` to paragraph `last` is placed: its objects not placed yet are. *redo
 * where the text is to be placed again from *again, its floors and blocks ready. */
litryn_result litryn_optimizer_objects_place(litryn_optimizer_builder *,
                                             const litryn_optimizer_group *group, size_t last,
                                             litryn_optimizer_group *again, bool *redo);
/* The keep group of paragraph `first`, its first line `line`, moves on past the region that stands
 * in, to one its break starts at: its floor, for `reason` at paragraph `cause`. */
litryn_result litryn_optimizer_group_on(litryn_optimizer_builder *, size_t first, size_t line,
                                        litryn_paragraph_keep_reason reason, size_t cause);
/* The keep group, as far as it was tried, cannot stand in `region` as it asks, first at paragraph
 * `cause`. Where it opens that region, with nothing else in it, and no later one is taller, it
 * would be so in each: something it asks gives way there (litryn_optimizer_cut), one thing at a
 * time, and it is placed as if that had not been asked. *gives false where it goes on. */
litryn_result litryn_optimizer_group_gives(litryn_optimizer_builder *,
                                           const litryn_optimizer_group *, size_t region,
                                           size_t cause, bool *gives);
/* The region of result line `line`, of the last held ones or placed in this build. */
size_t litryn_optimizer_line_region(const litryn_paragraph_optimizer_result *, size_t line);
/* The text is placed again from the keep group *from on, as if nothing of it, or of what was tried
 * past it up to paragraph `last`, had been. The objects placed with it go too, and *from is an
 * earlier one where the text before it was set around one of them. */
void litryn_optimizer_text_again(litryn_optimizer_builder *, litryn_optimizer_group *from,
                                 size_t last);
/* Tables (litryn_paragraph_flow.cells, paragraph_tables.c): before paragraph pi is placed or its
 * plan looked up, in the keep group given, and once it is complete. Either may set table_redo. */
litryn_result litryn_optimizer_table_open(litryn_optimizer_builder *, size_t pi,
                                          const litryn_optimizer_group *);
litryn_result litryn_optimizer_table_close(litryn_optimizer_builder *, size_t pi,
                                           const litryn_optimizer_group *);
/* Whether paragraph pi closes a row that others of its table stand below, where that asks to stand
 * whole. */
bool litryn_optimizer_row_asks(const litryn_paragraph_flow *, size_t pi);
/* Whether paragraph pi closes a row that its table's `together` keeps with the next one now. */
bool litryn_optimizer_rows_kept(const litryn_optimizer_builder *, size_t pi);
/* Whether paragraph pi keeps two rows together that part all the same (litryn_paragraph_keep.pair).
 */
bool litryn_optimizer_pair_parts(const litryn_optimizer_builder *, size_t pi);
/* Whether paragraph pi, the last one placed, closes a row that the next one was kept with until its
 * table was known to part there or before it: the two are placed at one time. */
bool litryn_optimizer_row_open(const litryn_optimizer_builder *, size_t pi);
/* Whether the keep group up to paragraph `last` holds rows that keep together only where a region
 * holds them all: a table's, or one of its pairs. */
bool litryn_optimizer_table_asks(const litryn_optimizer_builder *, const litryn_optimizer_group *,
                                 size_t last);
/* That keep group breaks where it stands: it moves on to the next region or, where that did not
 * hold it either, or it opens its region, its table or pair parts where it stood. *gives false
 * where it asks nothing of the kind. It is to be placed again. */
litryn_result litryn_optimizer_table_gives(litryn_optimizer_builder *,
                                           const litryn_optimizer_group *, size_t last,
                                           bool *gives);
/* What tables from paragraph `from` on gave up of their keeps is asked again. */
void litryn_optimizer_tables_ask(litryn_optimizer_builder *, size_t from);
/* What the row above the one paragraph pi opens leaves free for its table's footer rows, which that
 * one leaves too where it stands below it. */
litryn_layout_unit litryn_optimizer_row_held(const litryn_optimizer_builder *, size_t pi);
/* No table from paragraph pi on is opened, nor a row of one placed. */
void litryn_optimizer_tables_rewind(litryn_optimizer_builder *, size_t pi);
/* The keep group up to paragraph `last` is placed and ends inside a table not settled: that table,
 * which its objects wait for; else NULL. */
litryn_optimizer_table *litryn_optimizer_table_awaited(const litryn_optimizer_builder *,
                                                       size_t last);
/* Whether paragraph pi opens a row that, in another region than the row before it, which does not
 * keep it (`kept`), goes on with its table there: below its header rows and above its footer rows,
 * which stand again. */
bool litryn_optimizer_row_parts(const litryn_paragraph_flow *, size_t pi, bool kept);
/* The first body row that opens at one of paragraphs [first, last] of a keep group, where its
 * table's header rows stand again above it or its footer rows are to stand again below; else
 * SIZE_MAX. */
size_t litryn_optimizer_rows_again(const litryn_optimizer_builder *, size_t first, size_t last);

/* The text is placed again from the keep group on. */
litryn_result litryn_optimizer_rewind(litryn_optimizer_builder *, const litryn_optimizer_group *);
/* The first paragraph of the keep group paragraph pi is in. */
size_t litryn_optimizer_group_first(const litryn_optimizer_builder *, size_t pi);

/* A walk's part (paragraph_walk.c). What the table that opens held back in the last generation, and
 * whether its footer rows are the same; false where it had none of the kind. */
bool litryn_optimizer_table_was(const litryn_optimizer_builder *, litryn_optimizer_table *);
/* Whether paragraph pi, in a table, stands in the one that paragraph `first` opens, the last before
 * it that this build opened: none that a walk holds opens between them. */
bool litryn_optimizer_table_holds(const litryn_optimizer_builder *, size_t first, size_t pi);
/* Whether paragraph pi, one of the last generation's that no edit made, closes a row that kept with
 * the next one, or did at first (litryn_optimizer_row.open). */
bool litryn_optimizer_held_open(const litryn_optimizer_builder *, size_t pi);
/* What the keep group from paragraph `first` on, which it holds, would be placed from, or, where
 * that moved with others, the first of them. */
void litryn_optimizer_held_group(const litryn_optimizer_builder *, size_t first,
                                 litryn_optimizer_group *);
/* The text is placed again from the keep group of paragraph `first` on: it holds nothing from there
 * on, and the table that is in the middle of is the builder's last. */
litryn_result litryn_optimizer_walk_back(litryn_optimizer_builder *, size_t first);
litryn_result litryn_optimizer_finish_segment(litryn_optimizer_builder *, litryn_optimizer_state *);
/* Appends a selected state's lines to the result (litryn_optimizer_finish_segment). */
litryn_result litryn_optimizer_set_state(litryn_optimizer_builder *,
                                         const litryn_optimizer_state *);
/* Every line of this paragraph has one height, so its text cannot change where it goes. */
bool litryn_optimizer_fast_uniform_vertical(const litryn_optimizer_builder *, size_t paragraph);
/* Whether lengthening a line of a paragraph past a break only widens it: false where some of its
 * text asks for negative letter spacing (LANGUAGE §6), which the line's last letter gives back as
 * it grows. */
litryn_result litryn_optimizer_fast_widening(const litryn_optimizer_builder *, size_t paragraph,
                                             bool *widens);
litryn_result litryn_optimizer_fast_create(litryn_optimizer_builder *);
/* Writes one paragraph's index entries, each once, before a search first reads them: with
 * `vertical`, its lines' vertical metrics too, which the uniform search reads none of. */
litryn_result litryn_optimizer_fast_paragraph(litryn_optimizer_builder *, size_t paragraph,
                                              bool vertical);
/* The line of one edge, the paragraph's `line_ordinal`, at b->search_measure from the index, its
 * break's patch and the rest of a word before it, once the break is prepared without composing or
 * shaping anything; edge->fast false asks for exact. Fills all a search reads of the edge, whatever
 * it held. */
litryn_result litryn_optimizer_fast_edge(litryn_optimizer_builder *, litryn_optimizer_candidate *,
                                         size_t start, litryn_compose_prefix *, size_t line_ordinal,
                                         litryn_optimizer_evaluated *);
/* What the ordinary callback gives line `line` of a composed edge. */
litryn_result litryn_optimizer_vertical(const litryn_paragraph_flow *,
                                        const litryn_optimizer_evaluated *, size_t line,
                                        litryn_paragraph_vertical *);
/* The same of a fast single line after `prefix`, `left` prepared at its break, from certificates;
 * *certified false when withheld. */
litryn_result litryn_optimizer_certified_vertical(litryn_optimizer_builder *,
                                                  const litryn_optimizer_candidate *, size_t start,
                                                  litryn_compose_prefix *prefix,
                                                  litryn_compose_prepared_boundary *left,
                                                  litryn_paragraph_vertical *, bool *certified);
/* A line composed where the index does not hold it: what it leaves of the word it breaks as its
 * break's prepared boundary has it, where they are alike. */
litryn_result litryn_optimizer_own_rest(litryn_optimizer_builder *, litryn_optimizer_candidate *,
                                        litryn_optimizer_evaluated *);
void litryn_optimizer_fast_destroy(litryn_optimizer_builder *);
/* The certificates of the lines this build's searches chose against their opportunities. */
litryn_result litryn_optimizer_fast_verify(litryn_optimizer_builder *,
                                           const litryn_line_compose_view *,
                                           const litryn_justification_view *,
                                           const litryn_font_expansion_view *,
                                           const litryn_tracking_view *);
litryn_result litryn_optimizer_tracking_prepare(litryn_optimizer_builder *,
                                                litryn_compose_prepared_boundary *);

/* A line of a plan, or of a path: its place in the flow from where its paragraph starts, or its
 * heights alone. */
typedef struct litryn_optimizer_plan_line
{
    litryn_paragraph_optimizer_line value;
    litryn_paragraph_expansion_line expansion;
    litryn_paragraph_tracking_line tracking;
} litryn_optimizer_plan_line;

/* With reuse_verify: whether ordinary policy gives the break of the line that state `s` of a
 * selection ends, `previous` the one before it, the text or the shaping its certificate gave. */
litryn_result litryn_optimizer_break_verify(litryn_optimizer_builder *,
                                            const litryn_optimizer_state *s,
                                            const litryn_optimizer_state *previous);

/* The heights of the lines state `s` of a selection ends, `previous` the one before it, in `lines`:
 * from certificates, or, where they are withheld, as the lines are composed. */
litryn_result litryn_optimizer_fast_heights(litryn_optimizer_builder *,
                                            const litryn_optimizer_state *s,
                                            const litryn_optimizer_state *previous,
                                            litryn_optimizer_plan_line *lines);

/* Borrow a materialized line directly, or project a retained one into
 * the caller's scratch. No mutation of the result while the line is read. */
const litryn_paragraph_optimizer_line *
litryn_optimizer_read_line(const litryn_paragraph_optimizer_result *, size_t,
                           litryn_paragraph_optimizer_line *);
const litryn_optimizer_plan_line *litryn_optimizer_plan_record(const struct litryn_optimizer_plan *,
                                                               size_t);
litryn_line_origin litryn_optimizer_plan_origin(const struct litryn_optimizer_plan *, size_t);
litryn_paragraph_flow_line litryn_optimizer_line_position(litryn_paragraph_flow_line,
                                                          const litryn_optimizer_cursor *);
/* Where the plan's line i stands, its paragraph starting from the cursor given. */
litryn_paragraph_flow_line litryn_optimizer_plan_position(const struct litryn_optimizer_plan *,
                                                          size_t i,
                                                          const litryn_optimizer_cursor *start);
/* What it has as a cell's; NULL for nothing. */
const litryn_optimizer_row *litryn_optimizer_plan_row(const struct litryn_optimizer_plan *);

litryn_result litryn_optimizer_output_paragraph(litryn_paragraph_optimizer_result *,
                                                const litryn_paragraph_optimizer_paragraph *);
/* Drops every selected paragraph and line, the held ones too. */
void litryn_optimizer_result_clear(litryn_paragraph_optimizer_result *r);
void litryn_optimizer_rewind_lines(litryn_paragraph_optimizer_result *, size_t lines);
void litryn_optimizer_rewind_paragraphs(litryn_paragraph_optimizer_result *, size_t keep);

/* A plan's lines set where it was, from the cursor given; there is room for the paragraph too. */
litryn_result litryn_optimizer_output_lines(litryn_optimizer_builder *, size_t paragraph,
                                            const litryn_optimizer_plan_line *, size_t count,
                                            const litryn_optimizer_cursor *);
/* The paragraph's path (builder.found) set, each line from where the one before ended: its values
 * are its record's, and its place and the totals up to it follow from *at, where the paragraph
 * starts, which then is where it ends. */
litryn_result litryn_optimizer_place_path(litryn_optimizer_builder *, size_t paragraph,
                                          litryn_optimizer_state *at);

litryn_result litryn_optimizer_reuse_begin(litryn_optimizer_builder *);
/* The paragraph as it is being set, at its measure and without the hyphens barred. A *hit restores
 * it complete, as it is set at last. A plan found that is to be placed afresh is *replayed, the
 * record it was saved with, its lines the paragraph's path; NULL for none. */
litryn_result litryn_optimizer_reuse_load(litryn_optimizer_builder *, size_t, bool *hit,
                                          const litryn_paragraph_optimizer_paragraph **replayed);
litryn_result litryn_optimizer_reuse_save(litryn_optimizer_builder *, size_t,
                                          const litryn_paragraph_optimizer_paragraph *);
/* A keep group is placed, up to the cursor: how far past there it read (builder.reached) is within
 * the generation's bound, and the next group starts. */
void litryn_optimizer_reuse_read(litryn_optimizer_builder *);
/* Line `ordinal` of a paragraph set free, its `last` or not, placed from *cursor on as the exact
 * search places it (paragraph_optimizer.c): its heights, its break in the text now, and its place.
 */
litryn_result litryn_optimizer_place_free_line(litryn_optimizer_builder *, size_t paragraph,
                                               size_t ordinal, bool last, litryn_paragraph_vertical,
                                               const litryn_line_plan_line *,
                                               litryn_optimizer_cursor *,
                                               litryn_paragraph_flow_line *);
litryn_u64 litryn_optimizer_reuse_identity(const litryn_optimizer_builder *, size_t paragraph);
/* Paragraph pi's composed lines' origins (PARAGRAPH_OPTIMIZATION "Kept lines"), before it is
 * saved: each line b->found names that equals the line it keeps keeps that line's origin; then the
 * old lines standing in runs of their making only partly kept are made new, and each stretch of new
 * lines takes one making from the request's ids. Under reuse_verify a line found kept but not equal
 * refuses. A replayed plan's lines (`replayed`) take theirs when it is saved
 * (litryn_optimizer_reuse_save): the replayed plan's where it keeps its identity, else new. */
litryn_result litryn_optimizer_reuse_origins(litryn_optimizer_builder *, size_t pi,
                                             const litryn_paragraph_optimizer_paragraph *,
                                             bool replayed);
/* What the composition, the notes' areas and a balanced frame are allocated with: the store's
 * allocator when a store may retain them, since they then outlive the render (and whatever owns
 * the render's allocator); else the result's. */
litryn_allocator litryn_optimizer_reuse_allocator(const litryn_optimizer_builder *);
/* The final composition, spacing, expansion, tracking and protrusion, checked against the selected
 * plan. */
litryn_result litryn_optimizer_replay(litryn_optimizer_builder *);

/* A stamp for the composition this build makes (litryn_line_compose_request.stamp), or zero. */
litryn_u64 litryn_optimizer_reuse_stamp(litryn_optimizer_builder *);
/* The last generation's composition and the lines this one takes of it, in the builder's
 * kept_takes: those of the paragraphs whose plans are its paragraphs' (equal plan identities and
 * first lines' origins), which the walk supplies and a full build finds by identity, and in the
 * other paragraphs those their search kept. None taken leaves out->previous NULL. */
litryn_result litryn_optimizer_reuse_composition(litryn_optimizer_builder *,
                                                 litryn_line_compose_reuse *out);
/* The final justification's request of this search (composition as given). */
litryn_justification_request litryn_optimizer_spacing_request(const litryn_optimizer_builder *,
                                                              const litryn_line_compose_result *);
void litryn_optimizer_reuse_rewind(litryn_optimizer_builder *, size_t paragraph);
/* Paragraph pi's plan as a cell's, to be written in, and where it starts; *row NULL without a plan
 * made in this build. */
litryn_result litryn_optimizer_reuse_row(litryn_optimizer_builder *, size_t pi,
                                         litryn_optimizer_cursor *start,
                                         litryn_optimizer_row **row);
/* That record says how `to`, which stands no further back than paragraph pi's start, left the
 * regions from `first` on (litryn_optimizer_row.exits). */
litryn_result litryn_optimizer_reuse_row_exits(litryn_optimizer_builder *, size_t pi, size_t first,
                                               const litryn_optimizer_cursor *to);
/* Paragraphs [first, past), a quarter-turned cell's set in the virtual suffix, stand one after
 * another from `top`. */
void litryn_optimizer_reuse_turned(litryn_optimizer_builder *, size_t first, size_t past,
                                   const litryn_optimizer_cursor *top);
/* Places paragraphs from `from` with the builder's cursor until a keep group starts at or past
 * `stop`, *reached that paragraph. An object they hold may have text before `from`, held or placed,
 * placed again too. */
typedef litryn_result (*litryn_optimizer_place_fn)(void *user, size_t from, size_t stop,
                                                   size_t *reached);
/* Reads what a walk places again, once the store's records are ready (litryn_optimizer_builder
 * .edits). */
litryn_result litryn_optimizer_edits_begin(litryn_optimizer_builder *);
/* Whether a walk may take the rest from the last generation. */
bool litryn_optimizer_edits_hold(const litryn_optimizer_builder *);
/* Builds the request whole, from nothing, staging its plans in `store` (an empty one), as the
 * walk's cold sequence under verify (litryn_paragraph_optimizer_request.reuse_verify). */
typedef litryn_result (*litryn_optimizer_cold_fn)(void *user, litryn_paragraph_reuse *store);
/* The paragraph-local edit (litryn_paragraph_optimizer_request.local_edit, PUBLISHING "The
 * paragraph-local edit"): the store's last generation taken but for what the edit changes. Walked
 * (*walked), every paragraph is placed, moved or stands, and the store's generation is made; else
 * nothing is placed yet, and no measurement lent to the build is known to hold. Under verify the
 * generation is compared with the one `cold` makes. */
litryn_result litryn_optimizer_walk(litryn_optimizer_builder *, litryn_optimizer_place_fn place,
                                    litryn_optimizer_cold_fn cold, void *user, bool *walked);
/* A complete staged generation keeps what it holds, not its doubled growth. Before adoption, so
 * its failure fails the build and adopts nothing. */
litryn_result litryn_optimizer_reuse_seal(litryn_optimizer_builder *);
/* The usual interval between a kept search's checkpoints, in lines (litryn_optimizer_resume_due): a
 * paragraph with no more keeps no search. */
#define LITRYN_OPTIMIZER_KEPT_LINES ((size_t)16)

/* A kept search of a part of a paragraph, from one mandatory break to the next or all of it
 * (PARAGRAPH_OPTIMIZATION "Resumed search"): the search in chunks, each the frontier at a
 * checkpoint and the selected states past it. Reference counted: held by the records of the
 * paragraphs that have the part, and its chunks shared by the kept searches made from it. */
typedef struct litryn_optimizer_resume litryn_optimizer_resume;

/* What is kept of a paragraph's searches with the plan they set (paragraph_record.c), reference
 * counted: what they read that is in no key, and the kept searches of its parts, if any are. */
typedef struct litryn_optimizer_record litryn_optimizer_record;

/* A kept value as another search has it: the kept one plus these, in modular arithmetic, the score
 * and its parts added as one fixed-point number. Candidates, bytes and lines count from the
 * part's start. */
typedef struct litryn_optimizer_resume_shift
{
    size_t bytes, candidates, lines, automatic, discretionaries;
    litryn_u64 score, overflow;
    litryn_u32 parts;
} litryn_optimizer_resume_shift;

/* Adds `by` and its parts to a score, both as one fixed-point number, modulo its size. */
static inline void litryn_optimizer_add_score(litryn_u64 *score, litryn_u32 *parts, litryn_u64 by,
                                              litryn_u32 by_parts)
{
    const litryn_u32 sum = *parts + by_parts;
    const bool carry = sum >= LITRYN_PARAGRAPH_DEMERIT_PARTS;
    *score += by + carry;
    *parts = carry ? sum - LITRYN_PARAGRAPH_DEMERIT_PARTS : sum;
}

/* An open start of a kept frontier: its candidate (SIZE_MAX: the paragraph's start), its states
 * (the frontier's next `count`) and whether an older start retired against its boundary. */
typedef struct litryn_optimizer_kept_group
{
    size_t candidate, count;
    bool midpoint;
} litryn_optimizer_kept_group;

/* A kept state's facts (litryn_optimizer_kept_state.flags, litryn_optimizer_kept_step.flags). */
enum
{
    LITRYN_KEPT_DISCRETIONARY = 1,
    LITRYN_KEPT_RETIRED = 2,
    LITRYN_KEPT_PREFIX = 4,      /* It held a prefix, which is not kept. */
    LITRYN_KEPT_FROM_PREFIX = 8, /* That prefix is composed only from its predecessor's. */
    LITRYN_KEPT_TWO_LINES = 16,  /* Its edge set two lines (one otherwise). */
    LITRYN_KEPT_PREPARED = 32,   /* A step's candidate was prepared; a frontier's state's prefix
                                  * is its candidate's own (litryn_optimizer_own_rest). */
    LITRYN_KEPT_FAST = 64        /* A step's records are the indexed search's. */
};

/* A state of a kept frontier: all an edge from it reads, and its totals. Where it holds a prefix
 * that is not its candidate's own, that is composed again from the candidate its line starts at
 * (`from`; SIZE_MAX the paragraph's start, and SIZE_MAX in any other state) and, with
 * LITRYN_KEPT_FROM_PREFIX, from its predecessor's, `prior` that state's place in the frontier
 * (UINT32_MAX where it is not there: then the frontier is not loaded). */
typedef struct litryn_optimizer_kept_state
{
    litryn_u64 score, overflow;
    size_t automatic, discretionaries, lines, from;
    litryn_u32 parts, hyphens, prior;
    unsigned char fitness, flags;
} litryn_optimizer_kept_state;

/* A state of the kept selection, less its lines and score, which are its plan's (its line count
 * names them, the last one's totals are its own): its candidate and counts. A frontier's state
 * is the selection's where the selection has a state at its candidate alike in fitness, hyphen,
 * hyphen run and line count, as no two states of one candidate are. */
typedef struct litryn_optimizer_kept_step
{
    size_t candidate, automatic, discretionaries, lines;
    litryn_u32 hyphens;
    unsigned char fitness, tolerance, flags, record_count;
} litryn_optimizer_kept_step;

/* One checkpoint of a kept search: the frontier before its candidate (the line count reached and
 * the last start that retired, BEFORE none in the paragraph), up to the next checkpoint's
 * candidate `end`, in the kept search's numbers; its groups and states as their chunk holds them,
 * read in those numbers through litryn_optimizer_kept_group_at and _state_at. Past a convergence
 * by another state's completion, and where the selection came another way, its selection is not its
 * chunk's but `selection`'s, which holds the crossing state's totals too (PARAGRAPH_OPTIMIZATION
 * "Least completions", "Ways"). */
typedef struct litryn_optimizer_kept_frontier
{
    size_t candidate, end, reached, retired_start;
    const struct litryn_optimizer_kept_chunk *chunk, *selection;
    size_t group_count, state_count;
    /* The least byte the edges of its candidates read, and the furthest; the greatest totals its
     * edges scored; which of its states the selection crosses the checkpoint from, the last
     * selected one before it (SIZE_MAX none, as of a search that selected nothing). */
    size_t back, reach;
    /* Maximum allowance of a patch retaining everything before back. Negative if unknown. */
    litryn_layout_unit patch_hang;
    litryn_u64 most_score, most_overflow;
    size_t crossing;
    litryn_optimizer_resume_shift shift, selection_shift;
} litryn_optimizer_kept_frontier;

/* What the best path from a state to the paragraph's end adds to its totals, compared as better()
 * compares totals (PARAGRAPH_OPTIMIZATION "Cost to go"); `reaches` false where no path does. */
typedef struct litryn_optimizer_ahead
{
    litryn_u64 score, overflow;
    size_t automatic, discretionaries, lines;
    litryn_u32 parts;
    bool reaches;
} litryn_optimizer_ahead;

/* How a state goes on (PARAGRAPH_OPTIMIZATION "Least completions"): its cost to go, the state its
 * least completion's next line ends in, and, of a checkpoint's frontier state, its place in the
 * order the search prefers paths of equal totals in, by the completions of that frontier's states.
 */
typedef struct litryn_optimizer_onward
{
    litryn_optimizer_ahead cost;
    litryn_u32 next, rank;
} litryn_optimizer_onward;

/* An edge a logging search admitted (litryn_optimizer_resumption.edges): the state it leaves and
 * the one it reached, as indices of the search's states, and what it added; its overflow, where it
 * adds any, in `overflows` with its index. */
typedef struct litryn_optimizer_logged_edge
{
    litryn_u64 score;
    litryn_u32 from, to, parts;
    unsigned char automatic, discretionaries, lines, overflows;
} litryn_optimizer_logged_edge;

typedef struct litryn_optimizer_logged_overflow
{
    size_t edge;
    litryn_u64 overflow;
} litryn_optimizer_logged_overflow;

/* A frontier being kept while a search runs (litryn_optimizer_resume_mark): from its candidate on,
 * its groups and states at [group_at, + group_count) and [state_at, + state_count) of the
 * resumption's, and the greatest totals the search scores before the next. `patched`: the bytes
 * read by the breaks' patches that its lines before the next asked for. A candidate past it may
 * have one that only a line from before it asked for, which a search resumed there never makes. */
typedef struct litryn_optimizer_kept_mark
{
    size_t candidate, reached, retired_start;
    size_t group_at, group_count, state_at, state_count;
    size_t covered; /* One plus the tail checkpoint whose width proof closed this range, or zero. */
    size_t looked;  /* One past the last candidate a line from this frontier on looked at, or zero
                     * where none is past the next frontier's. */
    litryn_optimizer_range patched;
    litryn_u64 most_score, most_overflow;
} litryn_optimizer_kept_mark;

/* The first lines a paragraph sets otherwise than the rest: their number (one at least, the first
 * line's indent being its own), and where the text set for them ends (a drop cap's word, a first
 * line whose end is given), counted from the paragraph's start. */
typedef struct litryn_optimizer_first_lines
{
    size_t lines, end;
} litryn_optimizer_first_lines;

/* The parts of what a paragraph's searches read beside its text (litryn_optimizer_recall.context),
 * in order: what every line reads, and what the first ones alone read. */
typedef enum litryn_optimizer_context_part
{
    LITRYN_OPTIMIZER_CONTEXT_LINES,
    LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES,
    LITRYN_OPTIMIZER_CONTEXT_PARTS
} litryn_optimizer_context_part;

/* A paragraph's text as its searches read it, every number from the paragraph's first: the
 * shaping's rows, shared with its result, which hold its line breaks and its hyphenation. */
typedef struct litryn_optimizer_held_text
{
    litryn_blocks rows;
    litryn_u64 id;
    size_t length;
} litryn_optimizer_held_text;

/* A plan of the store's last generation that may lend its lines to the paragraph being set: its
 * place there (SIZE_MAX: none), what is kept of the searches that chose them, and whether its
 * first lines too read beside the text what this one's do. */
typedef struct litryn_optimizer_lender
{
    size_t plan;
    const litryn_optimizer_record *record;
    bool first_lines;
} litryn_optimizer_lender;

/* A part of a paragraph whose searches are kept: its bytes [start, end) from the paragraph's
 * start, the paragraph's line it begins at, and its searches, one for each it ran, the last first
 * (one reference). */
typedef struct litryn_optimizer_kept_part
{
    size_t start, end, line;
    const litryn_optimizer_resume *searches;
} litryn_optimizer_kept_part;

/* The lines of a plan as a search counts them: the plan's place in the store's last generation
 * (SIZE_MAX: none), its line that a line count of zero is before and the byte of the text now that
 * their places are counted from, both modulo SIZE_MAX + 1; what moves their totals, which count
 * from their paragraph's start, to count from the part's; and how many first lines their paragraph
 * has (litryn_optimizer_first_lines), and whether they read what this one's read. */
typedef struct litryn_optimizer_plan_lines
{
    size_t plan, line, start;
    litryn_optimizer_resume_shift totals;
    size_t own;
    bool same_own;
} litryn_optimizer_plan_lines;

/* What the searches of the paragraph being set take from the plans it had (PARAGRAPH_OPTIMIZATION
 * "Resumed search"), found once before the first of them (litryn_optimizer_record_find), and what
 * is kept of them. `keep`: whether they are, and take anything. What they read beside the text
 * (`context`), and where each part of it ends; and `said`, what of it is in no key. `head` and
 * `tail`: the records of two plans of the store's last generation, NULL for none, the first of
 * which read every input before byte `change` alike, and the second, `moved` bytes on, every one
 * from `settled` on (SIZE_MAX: none), all counted from the paragraph's start; and those plans'
 * lines, counted from their first. `apart`: a
 * part is searched from its start, reading and keeping nothing. `parts`: those of the record being
 * made, in order; `searches`: the kept ones of the part being searched, the last first. */
typedef struct litryn_optimizer_recall
{
    bool keep, apart;
    /* The paragraph's points read its original clusters; and its spaces may be bounded. */
    bool originals, bounded;
    litryn_vector context;
    size_t context_end[LITRYN_OPTIMIZER_CONTEXT_PARTS];
    litryn_u32 said;
    litryn_optimizer_first_lines first_lines;
    const litryn_optimizer_record *head, *tail;
    litryn_optimizer_plan_lines head_lines, tail_lines;
    size_t change, settled, moved;
    litryn_vector parts; /* litryn_optimizer_kept_part */
    const litryn_optimizer_resume *searches;
} litryn_optimizer_recall;

/* A kept byte where another text has it, moved by `by` modulo SIZE_MAX + 1, never before that
 * text's start (zero where the edit removed what held it). */
static inline size_t litryn_optimizer_moved_byte(size_t at, size_t by)
{
    return by > SIZE_MAX / 2 && at < (size_t)0 - by ? 0 : at + by;
}

/* A search's resumption (PARAGRAPH_OPTIMIZATION "Resumed search"). Found before it searches
 * (litryn_optimizer_resume_find): whether it keeps itself, and the two plans of the store's last
 * generation it may have lines of (`head_lines`, `tail_lines`), every input before `change` equal
 * to the first's, and those from `settled` (SIZE_MAX none) on to the second's, counted from the
 * start of the part searched. And the kept searches of the two that it reads, NULL for none:
 * `head`, whose checkpoint `head_entry` (SIZE_MAX none) it resumes at, its candidate `candidate`;
 * and `tail`, its own moved by `shift` (bytes and candidates), where it may converge. The lines are
 * counted as their states count them. While it searches: the frontiers
 * it keeps (`marks`, `groups`, `states`, and for each state its index here, `live`), the
 * checkpoints a verified search keeps (`layout`, candidates in order, NULL for its own), and where
 * it converged: the tail's checkpoint `converged` (SIZE_MAX none), and the shift from the tail's
 * numbers to its own there. */
typedef struct litryn_optimizer_resumption
{
    bool keep;
    litryn_optimizer_bound bound; /* It searches with. */
    const litryn_optimizer_resume *head, *tail;
    litryn_optimizer_plan_lines head_lines, tail_lines;
    size_t head_entry, candidate, change, settled;
    litryn_optimizer_resume_shift shift;
    litryn_vector marks, groups, states, live;
    litryn_optimizer_range patched; /* As a mark has it, since the last one. */
    const size_t *layout;
    size_t layout_count, layout_at;
    size_t converged, next_tail;
    /* The frontier it loaded, [loaded, loaded + loaded_count) of the states, as the head keeps
     * them (`frontier`), with for each the step of the head's selection it is (`path`, its
     * candidate SIZE_MAX where it is none), and the state that selection crosses the checkpoint
     * from (`crossed`, 0 the root, SIZE_MAX none). The line count of the state it starts from
     * (`base`). */
    size_t loaded, loaded_count, crossed, base;
    litryn_vector path, frontier;
    /* What the search restarts with where retirement's exchange did not hold, COMPLETE where it
     * did not restart: kept to there, with no selection. `searched` ends the candidates it reached:
     * those from it on still have the states of the builder's search before, or, where the pass
     * ended at its dead starts (`dead`), none, and are no ends but base ones. */
    litryn_optimizer_bound restarted;
    size_t searched;
    bool dead;
    /* Where the selection came another way to the checkpoint resumed at than the head's
     * (PARAGRAPH_OPTIMIZATION "Ways"): the head's checkpoint from which on it did (`left`, SIZE_MAX
     * none), and the place in its frontier of the state it crosses each from there on from
     * (`passed`). */
    size_t left;
    litryn_vector passed;
    litryn_optimizer_resume_shift offset;
    /* Cost to go (PARAGRAPH_OPTIMIZATION "Cost to go"): whether the search's route decides past a
     * checkpoint by its states' keys alone (`key_local`: width retirement without the window of
     * lines), whether it logs its edges for each kept state's cost to go (`logging`: it keeps
     * itself and is key-local), and whether it converged by that cost (`ahead_converged`). While
     * it searches, transient: the edges it admitted (`edges`, `overflows`), for each member of a
     * folded group the state whose future it shares (`alias`, UINT32_MAX none), and the slots of
     * the candidate it is at before they are put in order (`slots`); once it is kept, how each
     * state goes on (`onward`) and each state in `live` past its checkpoint (`marked`), and while
     * each chunk's completions are found, its next frontier's places (`where`), the completions'
     * steps found (`memo`, `nodes`, `touched`, `stack`) and its states' first (`links`)
     * (PARAGRAPH_OPTIMIZATION "Least completions"). Where it converged by the completion of another
     * state than the one the tail's selection crosses from, that state's place in the frontier
     * (`completion`, SIZE_MAX none), the state it crosses each later checkpoint of the tail's from
     * (`crossings`). The first of the tail's checkpoints that its selection crosses from the same
     * state as this one's (`joined`: `converged`, or a later one on that completion; SIZE_MAX
     * none): from there on the two are one, moved by `joined_offset`. The candidates of a kept path
     * being composed, a completion's or a way's (`chain`). */
    bool key_local, logging, ahead_converged;
    litryn_vector edges, overflows, alias, slots, onward, marked;
    litryn_vector where, memo, nodes, touched, stack, links, chain, crossings;
    size_t completion, joined;
    litryn_optimizer_resume_shift joined_offset;
    litryn_optimizer_resume *kept; /* This search, kept (litryn_optimizer_resume_keep); or NULL. */
} litryn_optimizer_resumption;

/* A run of `count` lines of a path (builder.found), one after another: a plan's as they stand
 * there, from `kept` on, their places counted from byte `start` of the text now, modulo SIZE_MAX +
 * 1; or (NULL) this build's own, from `fresh` on among builder.fresh, `start` zero. `plan` is the
 * plan of the store's last generation whose lines they are, and `line` the first's place in it
 * (SIZE_MAX: none), though one of this build's own follows another line than there. `before`: how
 * many of the path's lines are before the run. */
typedef struct litryn_optimizer_found
{
    size_t plan, line, before, count, start, fresh;
    const litryn_optimizer_plan_line *kept;
} litryn_optimizer_found;

/* Byte interval the edges at a candidate read, including its states' prefixes and, with `patch`,
 * its patch. A hyphen's word is read only within the line, for hyphenate-zone. */
litryn_optimizer_range litryn_optimizer_fast_reads(const litryn_optimizer_builder *,
                                                   const litryn_optimizer_candidate *, bool patch);
/* The most a line that ends at a candidate may hang there, where no line from a parked start can
 * fit (PARAGRAPH_OPTIMIZATION "Dead starts"), negative where that is not known. */
litryn_result litryn_optimizer_patch_hang(litryn_optimizer_builder *,
                                          const litryn_optimizer_candidate *,
                                          litryn_layout_unit *hang);
void litryn_optimizer_resume_hold(const litryn_optimizer_resume *);
void litryn_optimizer_resume_let_go(const litryn_optimizer_resume *);
/* Adds the search x kept, if any, to the front of the list of a part's. */
void litryn_optimizer_resume_add(const litryn_optimizer_resume **list,
                                 litryn_optimizer_resumption *x);
litryn_result litryn_optimizer_resumption_init(litryn_optimizer_resumption *, litryn_allocator);
void litryn_optimizer_resumption_destroy(litryn_optimizer_resumption *);
/* Before a search of the part of the paragraph taken (builder.recall): whether it keeps itself, and
 * the kept searches it resumes from and converges on. */
void litryn_optimizer_resume_find(const litryn_optimizer_builder *, const litryn_optimizer_state *,
                                  litryn_optimizer_bound, litryn_optimizer_resumption *);
/* Clears what a search keeps as it runs; the next frontier it keeps starts its first chunk. */
void litryn_optimizer_resume_begin(litryn_optimizer_resumption *);
/* Whether a search keeps the frontier before candidate ci, the line count it reached `reached`:
 * a fixed number of lines past its last, through a gap without an open start, where its layout has
 * one, or where a checkpoint of the tail falls that it may converge at (*tail that checkpoint, else
 * SIZE_MAX). */
bool litryn_optimizer_resume_due(litryn_optimizer_resumption *, size_t ci, size_t reached,
                                 bool parked, size_t *tail);
/* Keeps the frontier before candidate ci: the last `group_count` groups and `state_count` states
 * (each with its index in `live`) appended to x's. */
litryn_result litryn_optimizer_resume_mark(litryn_optimizer_resumption *, size_t ci, size_t reached,
                                           size_t retired_start, size_t group_count,
                                           size_t state_count);
/* Whether a search that kept the frontier before candidate ci at the tail's checkpoint `tail`
 * converges there (PARAGRAPH_OPTIMIZATION "Resumed search"): every group and state alike, every
 * byte their edges read from the checkpoint on settled, and either their totals all differing by
 * one offset, or, on a key-local route, the state its best path crosses it from known by its total
 * and cost to go ("Cost to go"): the one the tail's selection crosses from, or another, whose
 * completion the tail kept ("Least completions"); no kept total past it overflowing by the offset.
 * Sets x->converged, x->offset (that state's), x->ahead_converged, x->completion and x->joined. */
bool litryn_optimizer_resume_converges(const litryn_optimizer_builder *,
                                       litryn_optimizer_resumption *, size_t ci, size_t tail);
/* A break's patch is asked for, which read bytes [start, end); and the search has ended: what is
 * asked for from then on is none of its frontiers'. */
void litryn_optimizer_resume_patched(litryn_optimizer_resumption *, size_t start, size_t end);
void litryn_optimizer_resume_ended(litryn_optimizer_resumption *);
/* What the line composer read for a line from the frontier kept last on. */
void litryn_optimizer_resume_looked(litryn_optimizer_resumption *, const litryn_optimizer_looked *);
/* A total the search compares, for the greatest of the frontier kept last. */
void litryn_optimizer_resume_most(litryn_optimizer_resumption *, litryn_u64 score,
                                  litryn_u64 overflow);
/* Where a search converged by another state's completion (x->completion): its candidates in the
 * search's numbers, to the checkpoint where the tail's selection goes on from the same state
 * (x->joined) or to the paragraph's end, in x->chain, and the frontier state it crosses each
 * checkpoint before that from in x->crossings. */
litryn_result litryn_optimizer_resume_completion(litryn_optimizer_resumption *);
/* That completion's state s is the one the tail's selection crosses x->joined from: by how much
 * that selection's totals move from there on, in x->joined_offset. */
litryn_result litryn_optimizer_resume_join(litryn_optimizer_resumption *,
                                           const litryn_optimizer_state *s);
/* The way of the state at `place` of the frontier the search resumed at, from the last checkpoint
 * where the head's selection is on it: that checkpoint in x->left, the way's candidates in x->chain
 * and the states it crosses the checkpoints from there on from in x->passed. */
litryn_result litryn_optimizer_resume_way(litryn_optimizer_resumption *, size_t place);
/* Whether a kept search selected; and, of one that did not, what it restarted with (COMPLETE: it
 * reached no end). */
bool litryn_optimizer_resume_selected(const litryn_optimizer_resume *);
litryn_optimizer_bound litryn_optimizer_resume_restarted(const litryn_optimizer_resume *);
/* Checkpoint i of a kept search (i below litryn_optimizer_resume_checkpoints). */
size_t litryn_optimizer_resume_checkpoints(const litryn_optimizer_resume *);
void litryn_optimizer_resume_checkpoint(const litryn_optimizer_resume *, size_t i,
                                        litryn_optimizer_kept_frontier *);
/* Group and state i of a kept frontier in its kept search's numbers. */
litryn_optimizer_kept_group litryn_optimizer_kept_group_at(const litryn_optimizer_kept_frontier *,
                                                           size_t i);
litryn_optimizer_kept_state litryn_optimizer_kept_state_at(const litryn_optimizer_kept_frontier *,
                                                           size_t i);
/* Where retirement last started before a kept frontier: none in the paragraph. */
#define LITRYN_KEPT_BEFORE SIZE_MAX
/* The kept selection's steps in order, from checkpoint `*entry`'s first (`*index` zero): each in
 * its kept search's numbers; false past the last. A search that selected nothing has none. */
bool litryn_optimizer_resume_next_step(const litryn_optimizer_resume *, size_t *entry,
                                       size_t *index, litryn_optimizer_kept_step *);
/* The same back: the step before place `*index` of checkpoint `*entry`, which then name it; false
 * before the first. */
bool litryn_optimizer_resume_step_before(const litryn_optimizer_resume *, size_t *entry,
                                         size_t *index, litryn_optimizer_kept_step *);

/* Whether a state that stands for a stretch of a kept selection (litryn_optimizer_state.taken)
 * stands for the head's, before the checkpoint resumed at, and not for the tail's. */
static inline bool litryn_optimizer_taken_before(const litryn_optimizer_resumption *x,
                                                 const litryn_optimizer_state *s)
{
    return x->head && s->candidate < x->candidate;
}

/* A logging search's edge from state `from` (totals `previous`) with totals `next`, before it is
 * admitted, then the state admission put it in; and that a folded group's member shares the
 * future of the state its group expanded. A value that does not fit stops the logging: the search
 * then keeps no cost to go. */
litryn_result litryn_optimizer_resume_log(litryn_optimizer_resumption *, size_t from,
                                          const litryn_optimizer_state *previous,
                                          const litryn_optimizer_state *next);
void litryn_optimizer_resume_logged(litryn_optimizer_resumption *, size_t admitted);
litryn_result litryn_optimizer_resume_alias(litryn_optimizer_resumption *, size_t member,
                                            size_t expanded);
/* Before and after a candidate's states are put in order: the edges logged into it since edge
 * `from` then name each slot where it stands. */
litryn_result litryn_optimizer_resume_slots(litryn_optimizer_resumption *,
                                            const litryn_optimizer_state *first, size_t count);
void litryn_optimizer_resume_ordered(litryn_optimizer_resumption *, size_t from,
                                     const litryn_optimizer_state *first, size_t first_index,
                                     size_t count);
/* Keeps the search just selected (b->reverse) over the part taken for the next: the head's
 * checkpoints before the one it resumed at, its own frontiers with the steps of the selection past
 * them and, where it logged its edges, each state's cost to go, and from where it converged the
 * tail's, moved; a failure keeps none. The edge log is released before the search is kept. */
litryn_result litryn_optimizer_resume_keep(litryn_optimizer_builder *,
                                           litryn_optimizer_resumption *);
/* Whether a resumed search is the one from the paragraph's start (the verify control): every
 * checkpoint's frontier and steps equal, in their own numbers, and its greatest totals no less. A
 * frontier does not keep which starts are parked (PARAGRAPH_OPTIMIZATION "Dead starts"), so a
 * resumed search scores a line from each again before it parks it. A pass that fails may thus end
 * sooner from the start, before a checkpoint the other went on from: `ended` then ends the
 * candidates it read (SIZE_MAX: it read as many), the checkpoints before there are equal, and
 * neither search selects anything. */
bool litryn_optimizer_resume_equal(const litryn_optimizer_resume *resumed,
                                   const litryn_optimizer_resume *fresh, size_t ended);

/* ---- A paragraph's kept record (paragraph_record.c). ---- */

litryn_result litryn_optimizer_recall_init(litryn_optimizer_recall *, litryn_allocator);
void litryn_optimizer_recall_destroy(litryn_optimizer_recall *);
void litryn_optimizer_record_hold(const litryn_optimizer_record *);
void litryn_optimizer_record_let_go(const litryn_optimizer_record *);
/* Before the searches of the paragraph set free, `whole` by one, else one for each part from a
 * mandatory break to the next: what they take from the records of the plans it had
 * (builder.recall). They are those of its candidates [*first, *end): what the parts before and
 * after them read is as it was there. */
litryn_result litryn_optimizer_record_find(litryn_optimizer_builder *, bool whole, size_t *first,
                                           size_t *end);
/* The lines and the kept searches of the parts before candidate `at`, which are the head's plan's,
 * or, with `tail`, of those from it on, the tail's, as the next ones of the path and of the record
 * being made. */
litryn_result litryn_optimizer_record_take(litryn_optimizer_builder *, bool tail, size_t at);
/* How many of a plan's lines end at byte `at` of its paragraph or before it. */
size_t litryn_optimizer_lines_to(const litryn_optimizer_plan_line *, size_t count, size_t at);
/* Adds the part just searched, whose lines begin at the paragraph's line `line`, to the record
 * being made, if one of its searches is kept. */
litryn_result litryn_optimizer_record_add(litryn_optimizer_builder *, size_t line);
/* The record of the searches made (builder.record): the plan they chose may lend its lines. */
litryn_result litryn_optimizer_record_keep(litryn_optimizer_builder *);
/* The part of a record that starts, or with `end` that ends, at a byte; NULL for none. */
const litryn_optimizer_kept_part *litryn_optimizer_record_part(const litryn_optimizer_record *,
                                                               size_t at, bool end);

/* ---- The lines of a path. ---- */

/* After a selection (b->reverse) by a search resumed by x, or by any other: appends its lines in
 * order to b->found, in runs that name the lines of a plan of the store's last generation they keep
 * (PARAGRAPH_OPTIMIZATION "Kept lines"). While b->selecting those that are no plan's as it holds
 * them go to b->fresh, with their heights. */
litryn_result litryn_optimizer_resume_found(litryn_optimizer_builder *,
                                            const litryn_optimizer_resumption *x);
/* How many lines the path has so far (builder.found). */
size_t litryn_optimizer_found_lines(const litryn_optimizer_builder *);
/* Lines [at, at + count) of a plan, counted as `of` counts them, as the path's next ones. */
litryn_result litryn_optimizer_found_run(litryn_optimizer_builder *,
                                         const litryn_optimizer_plan_lines *of, size_t at,
                                         size_t count);
/* The plans whose lines paragraph pi may have before the edit and past it, and whose searches its
 * own may resume from and converge on (PARAGRAPH_OPTIMIZATION "Resumed search"): the store's last
 * generation's of the paragraph it was, or, where the edit made it again, of the first and the last
 * of those the edit replaced. Every line of theirs but the first ones read beside the text what its
 * own read. */
void litryn_optimizer_reuse_lenders(const litryn_optimizer_builder *, size_t pi,
                                    litryn_optimizer_lender *head, litryn_optimizer_lender *tail);
/* The shaping the store's last generation followed, its paragraphs in its plans' order. */
const litryn_typesetting_held *litryn_optimizer_reuse_shaping(const litryn_optimizer_builder *);
/* The lines of the store's last generation's plan at `plan`, as it holds them: their places
 * relative to its paragraph, their source its own; NULL where it has none. */
const litryn_optimizer_plan_line *
litryn_optimizer_reuse_plan_lines(const litryn_optimizer_builder *, size_t plan, size_t *count);
bool litryn_optimizer_reuse_resuming(const litryn_optimizer_builder *);

/* What of the key of the plan staged last a search for its breaks reads beside its text's: how the
 * paragraph is set, of which the bytes from `own` on are read for its first lines alone. */
typedef struct litryn_optimizer_key_part
{
    const unsigned char *data;
    size_t own, length;
} litryn_optimizer_key_part;

/* False: there is none. */
bool litryn_optimizer_reuse_context(const litryn_optimizer_builder *, litryn_optimizer_key_part *);
void litryn_optimizer_reuse_finish(litryn_optimizer_builder *, bool);
#endif
