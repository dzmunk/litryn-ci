/* The typography builder's private state and the calls its files make into each other. */
#ifndef LITRYN_TYPOGRAPHY_INTERNAL_H
#define LITRYN_TYPOGRAPHY_INTERNAL_H

#include "typography_build.h"

typedef litryn_typography_builder builder;
typedef litryn_typography_shape shape;

/* Every semantic refusal stops the same operation-local build. No partial table
 * is exposed, and ordinary query/allocator errors keep their litryn_result. */
#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK || b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED) \
        { \
            return status_; \
        } \
    } while (0)

/* Room for one of a closed set of option words (`numbered`, `title`, `first`): a Symbol longer
 * is none of them. */
#define WORD_BYTES 32u

/* The paragraph box (LANGUAGE §6), read as a frame's paint is (fill, stroke, corner) and its
 * inset and box-width. A value that is wrong is located at it; a refusal leaves the box unread. */
enum
{
    BOX_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_DASH | LITRYN_LINE_CAP |
        LITRYN_LINE_JOIN | LITRYN_LINE_ALIGN,
    STYLE_LINE = BOX_LINE | LITRYN_LINE_START | LITRYN_LINE_END /* Whatever it is a style of. */
};

typedef struct native_option native_option;

/* A generated table's, row's or cell's option (LANGUAGE §9): its node's settings at `key`, a
 * record's parts and a list's entries at dotted keys below it (`stroke.top.width`). Its values have
 * the source's meaning and admission; a refusal names no source, only the call that built it. */
struct native_option
{
    const litryn_content_value *value;
    litryn_content_handle node;
};

/* The box a block scope's found properties make (shape->box, shape->box_set), into `out`; with
 * `own`, each property bit `own->set` holds is a generated element's own option instead, named
 * by `own->keys` (LANGUAGE §9). */
typedef struct native_box
{
    const native_option *option;
    unsigned set;
    const char *keys[LITRYN_PUBLISHING_BOX_PROPERTIES];
} native_box;

/* An element's styles (LANGUAGE §6): its own `style:` (step 2, `own`, may be null) first, then
 * its `for:` styles (step 3), most specific first: a property a
 * more specific style sets hides a less specific one's. At equal specificity the document's
 * styles hide a library's and a later library's an earlier one's; within one origin, a style
 * built on another matching style refines it, and two otherwise unrelated styles setting one
 * property on this element refuse here. Text goes to the candidates, paragraph fields to
 * `paragraph` (may be NULL); `style_id` gets the most specific style, whose chain supplies the
 * paragraph's composition, and `text_set` the text properties the styles set. */
/* The registry classes a text element takes among its own options (LANGUAGE §6 step 1). */
#define OWN_TEXT (1u << LITRYN_PROPERTY_TEXT)
#define OWN_ALL \
    (OWN_TEXT | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION) | \
     (1u << LITRYN_PROPERTY_BOX))

/* The kind a numbered element's `for:` styles select (LANGUAGE §8), as collect_for reads it:
 * `\\heading(level:)`, `\\figure(kind:)`, `\\list(kind: numbered, level:)`, … */
typedef struct counted_kind
{
    const char *command;
    unsigned level;
    const char *variant;
} counted_kind;

/* What `\\ref(show:)` asks of its target (LANGUAGE §8). */
typedef enum reference_show
{
    SHOW_LABEL,  /* The formatted label, "Figure 2.1"; the default. */
    SHOW_NUMBER, /* Only its number, "2.1". */
    SHOW_TITLE,
    SHOW_LABEL_TITLE, /* The label, a space and the title, "1.3 The ford". */
    SHOW_PAGE         /* The label of the page its target was set on (LANGUAGE §12). */
} reference_show;

/* A numbered element's `mark-style:` (a note's mark in the text) or `label-style:` (its label,
 * `label`; LANGUAGE §8): written on it, else the nearest in its `style:` chain, else the most
 * specific `for:` style of its kind setting one; "" when none does. */
/* Which counter property counter_style_of reads (LANGUAGE §8): a note's `mark-style:`, a
 * label's `label-style:`, or a caption's `label-separator:`. */
enum
{
    COUNTER_MARK_STYLE,
    COUNTER_LABEL_STYLE,
    COUNTER_SEPARATOR
};

enum
{
    ANCHOR_ABOVE = 0,
    ANCHOR_INLINE,
    ANCHOR_TOP,
    ANCHOR_BOTTOM,
    ANCHOR_OUTSIDE,
    ANCHOR_INSIDE,
    ANCHOR_FREE
};

litryn_result litryn_typography_evaluate_named(builder *b, litryn_authored_handle value,
                                               litryn_quantity_evaluation *out);

litryn_result litryn_typography_whole(builder *b, litryn_authored_handle node,
                                      litryn_authored_origin *out);

litryn_result litryn_typography_copy_origin(builder *b, litryn_authored_origin origin, void *out);

litryn_result litryn_typography_name(builder *b, litryn_authored_handle node, char *bytes,
                                     size_t capacity, bool *fits);

litryn_result litryn_typography_held_one(builder *b, litryn_authored_handle node, const char **out,
                                         bool *fits);

litryn_result litryn_typography_declared_name(builder *b, litryn_authored_handle node,
                                              const char **out, bool *fits);

litryn_result litryn_typography_library_qualified(builder *b, litryn_authored_origin at,
                                                  const char **out);

litryn_result litryn_typography_append_candidate(builder *b, litryn_typography_property property,
                                                 litryn_typography_contribution kind,
                                                 litryn_authored_handle supplier,
                                                 litryn_authored_handle value);

void litryn_typography_first_stop(const litryn_stop_table *stops, const litryn_gradient *g,
                                  litryn_u32 *rgb, litryn_ink *ink);

litryn_result litryn_typography_collect_property(builder *b, litryn_authored_entry entry,
                                                 litryn_authored_entry_kind role,
                                                 litryn_typography_contribution kind);

bool litryn_typography_box_refused(const builder *b);

litryn_result litryn_typography_box_paint(builder *b, litryn_authored_handle h, bool *painted,
                                          unsigned rgb[3], litryn_ink *ink,
                                          litryn_gradient *gradient);

litryn_result litryn_typography_share(builder *b, litryn_authored_handle value, bool *given,
                                      litryn_quantity_rational *out);
litryn_result litryn_typography_box_length(builder *b, litryn_authored_handle h, bool positive,
                                           litryn_quantity_length *out);

litryn_result litryn_typography_named_box_record(builder *b, litryn_authored_handle h,
                                                 litryn_authored_handle *out);

litryn_result litryn_typography_box_parts(builder *b, litryn_authored_handle h,
                                          const char *const parts[4],
                                          litryn_quantity_length out[4]);

litryn_result litryn_typography_box_line(builder *b, litryn_authored_handle h, unsigned accepted,
                                         litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts);

const litryn_publishing_value *litryn_typography_graph_value(const litryn_publishing_view *view,
                                                             const char *litryn_typography_name,
                                                             size_t length);

/* What a box has where its own options, its style and its `for:` styles write none (LANGUAGE
 * "Built-in looks"): a paragraph's inset where it paints, a table's edges above and below it, the
 * edge below a table's header. */
typedef enum litryn_typography_box_look
{
    LITRYN_TYPOGRAPHY_BOX_PLAIN,
    LITRYN_TYPOGRAPHY_BOX_PARAGRAPH,
    LITRYN_TYPOGRAPHY_BOX_TABLE,
    LITRYN_TYPOGRAPHY_BOX_HEADER
} litryn_typography_box_look;

/* A scope's box from what `s` collected, under the values a script gives itself (`own`, NULL for
 * source) and over its look; `inset` is what each side of its inset keeps where no record names it,
 * zero when NULL. */
litryn_result litryn_typography_box_read(builder *b, const shape *s, const native_box *own,
                                         litryn_typography_box_look look,
                                         const litryn_quantity_length inset[4],
                                         litryn_paragraph_box *out);

void litryn_typography_note_rule(const litryn_publishing_note_area *area,
                                 litryn_paragraph_box *box);

bool litryn_typography_native_find(const native_option *o, const char *key,
                                   litryn_content_setting *out);

litryn_result litryn_typography_native_below(builder *b, const native_option *o, const char *key,
                                             size_t *below, bool *litryn_typography_whole);

litryn_result litryn_typography_native_refuse(builder *b, litryn_typography_outcome outcome);

bool litryn_typography_native_word(const litryn_content_setting *s, const char *word);

litryn_result litryn_typography_native_choice(builder *b, const litryn_content_setting *s,
                                              const char *const *words, unsigned char *out);

litryn_result litryn_typography_native_length(builder *b, const litryn_content_setting *s,
                                              bool positive, litryn_quantity_length *out);

/* The space the table of context `parent` writes above it (`side` 0) or below it (1), on the
 * caption standing there, whose options and styles write none. */
void litryn_typography_caption_space(const builder *b, size_t parent, size_t side,
                                     litryn_publishing_paragraph *p);

litryn_result litryn_typography_native_integer(builder *b, const litryn_content_setting *s,
                                               unsigned limit, unsigned *out);

litryn_result litryn_typography_native_line(builder *b, const native_option *o, const char *key,
                                            litryn_publishing_graphic *g,
                                            litryn_publishing_parts *parts);

litryn_result litryn_typography_native_parts(builder *b, const native_option *o, const char *key,
                                             const char *const parts[4],
                                             litryn_quantity_length out[4]);

/* The shape's box property k is the last style chain's, over everything that chain set of it. */
void litryn_typography_chain_box_take(builder *b, unsigned k);
/* The last style chain's values of box property k under everything the shape has of it: a less
 * specific style's (LANGUAGE §6), which the record it is under merges with by name. */
void litryn_typography_chain_box_under(builder *b, unsigned k);
/* The shape's own `value` of box property k, written on the element over what its styles set. */
litryn_result litryn_typography_box_own(builder *b, shape *s, unsigned k,
                                        litryn_authored_handle value);

litryn_result litryn_typography_collect_named_id(builder *b, const char *id,
                                                 litryn_authored_handle subject,
                                                 litryn_publishing_paragraph *paragraph);

/* A graph's paragraph record made one the store's contexts can hold: its tab stops, a list of the
 * graph's, named in the store's own table. */
litryn_result litryn_typography_own_tab_stops(builder *b, litryn_publishing_paragraph *paragraph);

void litryn_typography_paragraph_field(litryn_publishing_paragraph *into,
                                       const litryn_publishing_paragraph *from, unsigned field);

litryn_result litryn_typography_style_reference(builder *b, litryn_authored_handle value,
                                                const char **id);

bool litryn_typography_own_property(shape *out, litryn_authored_handle node, const char *key);

litryn_result litryn_typography_scope_composition(builder *b, const char *style,
                                                  litryn_authored_handle local,
                                                  litryn_composition_resolution *out);

/* The composition of a scope whose styles and options are read, to write a field of it: the
 * enclosing scope's where it has none of its own. */
litryn_result litryn_typography_composition_of(builder *b, shape *out);

litryn_result litryn_typography_matching_styles(builder *b, const char *command, unsigned level,
                                                const char *kind, size_t first, size_t *small,
                                                size_t room, size_t **matched, size_t *count,
                                                bool *read);

litryn_result litryn_typography_collect_for_id(builder *b, const char *command, unsigned level,
                                               const char *kind, litryn_authored_handle node,
                                               litryn_authored_handle own, const char *own_id,
                                               litryn_publishing_paragraph *paragraph,
                                               const char **style_id, bool *text_set);

litryn_result litryn_typography_collect_for(builder *b, const char *command, unsigned level,
                                            const char *kind, litryn_authored_handle node,
                                            litryn_authored_handle own,
                                            litryn_publishing_paragraph *paragraph,
                                            const char **style_id, bool *text_set);

litryn_result litryn_typography_indent_next_value(builder *b, litryn_authored_handle node);

/* Where an element stands across its column: its align word (LITRYN_TYPOGRAPHY_ALIGN_*), the value
 * that says it (none for a library's, or where nothing written on it or its styles does), and
 * whether an element round it does. */
typedef struct litryn_typography_place
{
    unsigned char align;
    bool around;
    litryn_authored_handle value;
} litryn_typography_place;

litryn_result litryn_typography_styled_align(builder *b, litryn_authored_handle node,
                                             const char *command, const char *kind,
                                             litryn_authored_handle own, const char *own_id,
                                             litryn_typography_place *out);
bool litryn_typography_align_written(const litryn_composition_resolution *);
unsigned char litryn_typography_place_said(const litryn_composition_spec *);
litryn_result litryn_typography_equation_place(builder *b, const litryn_typography_place *at,
                                               bool numbered, shape *out);
litryn_result litryn_typography_indent_next_of(builder *b, litryn_authored_handle node,
                                               const char *command, unsigned level,
                                               const char *kind, litryn_authored_handle own,
                                               const char *own_id, shape *out);

litryn_result litryn_typography_heading_styles(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_named(builder *b, litryn_authored_handle binding,
                                              litryn_publishing_paragraph *paragraph,
                                              litryn_composition_spec *composition,
                                              const char **style_id);

/* What the style `id` sets in the scope that names it, written or Lua's: its text properties, and
 * where asked its paragraph fields with its box, and its composition. `subject` is where it is
 * named, null in generated Content; `*style_id` becomes `id`. */
litryn_result litryn_typography_collect_scope_style(builder *b, const char *id,
                                                    litryn_authored_handle subject,
                                                    litryn_publishing_paragraph *paragraph,
                                                    litryn_composition_spec *composition,
                                                    const char **style_id);

/* litryn_typography_collect_scope_style of the style a scope's subject or a text owner's
 * `text-style:` names, `value_node` its symbol. */
litryn_result litryn_typography_collect_named_value(builder *b, litryn_authored_handle value_node,
                                                    litryn_publishing_paragraph *paragraph,
                                                    litryn_composition_spec *composition,
                                                    const char **style_id);

litryn_result litryn_typography_collect_defaults(builder *b);

/* An element's built-in space before and after where its options and styles write none, each one
 * over that many to an inch: 6 is 12pt, 12 is 6pt. */
void litryn_typography_space_look(litryn_publishing_paragraph *p, unsigned before, unsigned after);

litryn_result litryn_typography_text_look(builder *b, const litryn_typography_look *look,
                                          size_t parent, litryn_authored_handle supplier,
                                          const bool *set);

litryn_result litryn_typography_generated_bytes(builder *b, shape *out, const void *bytes,
                                                size_t length, const char *after);

litryn_result litryn_typography_generated_text(builder *b, shape *out, const char *first,
                                               const char *after);

litryn_result litryn_typography_marker_hold(builder *b, shape *out, const char *bytes,
                                            size_t length);

/* The label of `entry` as the element's generated text, the bytes of `after` behind it, or with no
 * label those of `without`; and as an item's marker. What begins with a label says so
 * (shape.label_length). */
litryn_result litryn_typography_label_text(builder *b, shape *out,
                                           const litryn_semantic_entry *entry, const char *after,
                                           const char *without);

litryn_result litryn_typography_label_marker(builder *b, shape *out,
                                             const litryn_semantic_entry *entry);

litryn_result litryn_typography_counter_value(builder *b, litryn_authored_handle value, bool start);

litryn_result litryn_typography_collect_heading(builder *b, litryn_authored_handle node,
                                                shape *out);

litryn_result litryn_typography_collect_today(builder *b, litryn_authored_handle node, shape *out);
litryn_result litryn_typography_today(builder *b, litryn_authored_handle at, const void *format,
                                      size_t length, shape *out);
litryn_result litryn_typography_today_text(builder *b, shape *out, size_t context);
litryn_result litryn_typography_native_options(builder *b, litryn_authored_handle node, shape *out,
                                               const char *const *keys,
                                               litryn_authored_handle *values, bool body);

litryn_result litryn_typography_value_kind(builder *b, litryn_authored_handle value,
                                           litryn_authored_kind expected);

litryn_result litryn_typography_value_symbol(builder *b, litryn_authored_handle value,
                                             const char **id);

litryn_result litryn_typography_collect_color(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_nobreak(builder *b, litryn_authored_handle node,
                                                shape *out);

litryn_result litryn_typography_collect_break(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_quote(builder *b, litryn_authored_handle node, shape *out);
litryn_result litryn_typography_collect_title(builder *b, litryn_authored_handle node, bool author,
                                              shape *out);

litryn_result litryn_typography_value_word(builder *b, litryn_authored_handle value,
                                           char word[WORD_BYTES]);

litryn_result litryn_typography_reference_text(builder *b, const char *label, reference_show show,
                                               shape *out);

litryn_result litryn_typography_page_read(builder *b, litryn_authored_handle reader,
                                          const char *label, shape *out);

litryn_result litryn_typography_reference_shape(builder *b, litryn_authored_handle node,
                                                shape *out);

litryn_result litryn_typography_collect_contents(builder *b, litryn_authored_handle node,
                                                 shape *out);

litryn_result litryn_typography_contents_paragraph(builder *b, litryn_authored_handle node,
                                                   unsigned level, shape *out);

litryn_result litryn_typography_counter_style_of(builder *b, litryn_authored_handle node,
                                                 litryn_authored_handle own, const char *named,
                                                 counted_kind kind, unsigned which,
                                                 const char **id);

litryn_result litryn_typography_label_style(builder *b, litryn_authored_handle node,
                                            litryn_authored_handle own,
                                            litryn_authored_handle written, counted_kind kind,
                                            shape *out);

counted_kind litryn_typography_note_kind(bool footnote);

litryn_result litryn_typography_collect_note(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_endnotes(builder *b, litryn_authored_handle node,
                                                 shape *out);

litryn_result litryn_typography_collect_shared_text(builder *b, litryn_authored_handle node,
                                                    const litryn_authored_construct_info *construct,
                                                    shape *out, bool *shown);

litryn_result litryn_typography_collect_page_number(builder *b, litryn_authored_handle node,
                                                    bool count, shape *out);

litryn_result litryn_typography_generated_page_count(builder *b, shape *out);

litryn_result litryn_typography_generated_page_number(builder *b, shape *out);

litryn_result litryn_typography_collect_link(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_written_binding(builder *b, litryn_authored_handle node,
                                                const char *key, litryn_authored_handle *out);

litryn_result litryn_typography_written_value(builder *b, litryn_authored_handle node,
                                              const char *key, litryn_authored_handle *out);

litryn_result litryn_typography_collect_list(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_item(builder *b, litryn_authored_handle node, shape *out);

/* An item as its entry says: its marker, hanging in its indent, and the look its list's `for:`
 * styles give it and its label. `node` it and `list` its list, null for one a call made. */
litryn_result litryn_typography_item(builder *b, litryn_authored_handle node,
                                     litryn_authored_handle list,
                                     const litryn_semantic_entry *entry, shape *out);

litryn_result litryn_typography_nudge_length(builder *b, litryn_authored_handle value,
                                             litryn_quantity_length *out);

litryn_result litryn_typography_artwork_use(builder *b, litryn_authored_handle node, bool *out);

litryn_result litryn_typography_drawn_shape(builder *b, litryn_authored_handle node, bool *out);

litryn_result litryn_typography_anchored_wrap(builder *b, const litryn_authored_handle values[3],
                                              bool in_line, bool figure, shape *out);

litryn_result litryn_typography_collect_figure_visual(builder *b, litryn_authored_handle visual,
                                                      shape *out, bool anchored);

litryn_result litryn_typography_listed_value(builder *b, litryn_authored_handle value);

litryn_result litryn_typography_none_value(builder *b, litryn_authored_handle h, bool *none);

litryn_result litryn_typography_span_value(builder *b, litryn_authored_handle value, unsigned *out);

litryn_result litryn_typography_collect_figure(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_caption_label(builder *b, const litryn_semantic_entry *owner,
                                              const char *separator, shape *out);

litryn_result litryn_typography_caption_separator(builder *b, litryn_authored_handle node,
                                                  litryn_authored_handle written,
                                                  litryn_authored_handle own, const char *named,
                                                  char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1]);

litryn_result litryn_typography_collect_caption(builder *b, litryn_authored_handle node,
                                                shape *out);

litryn_result litryn_typography_table_integer(builder *b, litryn_authored_handle value,
                                              unsigned limit, unsigned *out);

litryn_result litryn_typography_align_value(builder *b, litryn_authored_handle value,
                                            unsigned char *align);

/* A numbered equation's `align:` read from its word's index: `outside` and `inside` become 0
 * (start) or 2 (end) by the page's side, and are refused at `value` if it is not known. */
litryn_result litryn_typography_spine_align(builder *b, litryn_authored_handle value,
                                            bool right_to_left, unsigned char *align);
litryn_result litryn_typography_native_align(builder *b, const litryn_content_setting *s,
                                             unsigned char *align);

litryn_result litryn_typography_anchor_word(builder *b, litryn_authored_handle value,
                                            unsigned admits, unsigned char *anchor);

litryn_result litryn_typography_edge_site(builder *b, litryn_authored_handle value,
                                          unsigned char anchor, shape *out);

litryn_result litryn_typography_collect_table(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_bare_cell(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_collect_row(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_stands_in_table(builder *b, litryn_authored_handle node,
                                                litryn_authored_kind kind);

litryn_result litryn_typography_part_entered(builder *b, litryn_authored_handle node, size_t parent,
                                             const shape *s, size_t at);

litryn_result litryn_typography_collect_cell(builder *b, litryn_authored_handle node, shape *out);

litryn_result litryn_typography_native_table(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, shape *out);

litryn_result litryn_typography_native_row(builder *b, const litryn_content_value *value,
                                           litryn_content_handle node, shape *out);

litryn_result litryn_typography_native_cell(builder *b, const litryn_content_value *value,
                                            litryn_content_handle node, shape *out);

litryn_result litryn_typography_collect_literal_command(builder *b, litryn_authored_handle node,
                                                        shape *out, bool listing);

litryn_result litryn_typography_literal_scope(builder *b, litryn_authored_handle node, bool listing,
                                              bool code, shape *out);

litryn_result litryn_typography_collect_equation(builder *b, litryn_authored_handle node,
                                                 shape *out);

litryn_result litryn_typography_equation_paragraph(builder *b, litryn_authored_handle node,
                                                   const char *own_id, shape *out);

litryn_result litryn_typography_anchored_object(builder *b, litryn_authored_handle node,
                                                bool placed_use, shape *out);

litryn_result litryn_typography_setting_name(builder *b, const litryn_content_value *value,
                                             litryn_content_handle node, const char *key,
                                             const char **out);

litryn_result litryn_typography_generated_nudge(builder *b, const litryn_content_value *value,
                                                litryn_content_handle node, shape *out);

litryn_result litryn_typography_generated_figure(builder *b, const litryn_content_value *value,
                                                 litryn_content_handle node,
                                                 litryn_content_node info, shape *out);

litryn_result litryn_typography_generated_object(builder *b, const litryn_content_value *value,
                                                 litryn_content_handle node, shape *out);

litryn_result litryn_typography_native_bare_cell(builder *b, litryn_content_node info,
                                                 size_t parent, shape *out);

static inline const litryn_semantic_index *index_of(const builder *b)
{
    return b->request->semantics ? b->request->semantics
                                 : litryn_publishing_semantics(b->request->publishing);
}

/* Whether the graph left node `h` of what is being read out (litryn_publishing_omits). */
static inline bool left_out(const builder *b, litryn_authored_handle h)
{
    return litryn_publishing_omits(b->request->publishing, b->request->authored, h);
}

static inline litryn_result refuse(builder *b, litryn_typography_outcome outcome,
                                   litryn_authored_handle node, litryn_typography_property property)
{
    b->resolution.outcome = outcome;
    b->resolution.subject = node;
    b->resolution.property = property;
    return LITRYN_OK;
}

static inline litryn_result structure_error(builder *b, litryn_authored_handle node)
{
    return refuse(b, LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE, node,
                  LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

static inline bool own_issue(litryn_authored_node_info info)
{
    /* A body or paragraph whose closer is missing closes at its recovery point and is read as
     * written; the missing closer is its problem, listed with the syntax's (LANGUAGE "Problems and
     * their stand-ins"). */
    if ((info.kind == LITRYN_AUTHORED_CONTENT || info.kind == LITRYN_AUTHORED_PARAGRAPH) &&
        (info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE) != 0)
    {
        return false;
    }
    const litryn_u32 inherited = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES |
                                 ((info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0
                                      ? LITRYN_AUTHORED_NODE_INCOMPLETE
                                      : 0u);
    return info.issue_count != 0 || (info.flags & ~inherited) != 0;
}

/* Whether `node`, which a table or a figure holds, is a problem standing as its bytes: none of its
 * rows, cells, pictures or captions. */
static inline litryn_result stands_as_bytes(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    return b->request->is_problem
               ? b->request->is_problem(b->request->problems, b->result->allocator, node, out)
               : LITRYN_OK;
}

/* Whether a construct has every part it is read by: it closes, and holds entries alone. */
static inline bool well_formed(const litryn_authored_construct_info *construct,
                               litryn_authored_node_info info)
{
    return construct->closes && info.child_count == 0 && info.reference_count == 0;
}

#endif
