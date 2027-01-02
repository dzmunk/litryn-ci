#ifndef LITRYN_TEST_LINEBREAK
#define LITRYN_TEST_LINEBREAK 0
#endif
#if LITRYN_TEST_LINEBREAK
#include <libunibreak/src/linebreak.h>
#endif
#include "edit_fixture.h"
#include "text_bytes.h"
#include "text_flow.h"
#include "typeset_fixture.h"
#include "typesetting.h"
#include "typesetting_rows.h"
#include "typesetting_window.h"
#include "utf8.h"

/* A paragraph shaped again from an earlier shaping is the same text shaped whole, wherever it was
 * changed and however what stands beside a change reads it: here a shaper joins letters across
 * marks and its run's ends, kerns pairs, sets ligatures, pairs flags and refuses, and a character
 * of no script takes the face before it, as fonts do.
 *
 * A text is written as a row of characters, where 1 to 8, 11 and 12 choose the style of those after
 * them, `*` is a margin note, `#` an inline object, `~` the end of one item and the start of
 * another in its style, and a tab and a line feed are what they are. A paragraph ends before `|`,
 * `^`, which gives the next one tab stops, `&`, which gives it a drop cap, `%`, which has it run
 * left to right whatever it says, `{`, which gives it a first line in a dark style, and `}`, which
 * gives it a drop cap and a first line in a large one; each starts in the first style. */
static const char scope_marks[] = "|^&%{}";

enum
{
    STYLES = 10,
    SCOPES = sizeof(scope_marks) - 1,
    LINED = 4, /* The first scope with a first line in a style of its own. */
    ROW = 4200,
    DARK = 600
};

typedef struct letter
{
    litryn_u32 value;
    size_t start;
} letter;

/* The characters of `length` bytes, `most` at most: the first ones, or the last ones in reverse. */
static size_t letters_of(const void *text, size_t length, bool reverse, size_t most, letter *out)
{
    const unsigned char *utf8 = text;
    size_t n = 0;
    size_t at = reverse ? length : 0;
    while (n < most && (reverse ? at > 0 : at < length))
    {
        size_t start = at - reverse;
        while (reverse && (utf8[start] & 0xc0) == 0x80)
        {
            --start;
        }
        const size_t bytes = litryn_utf8_scalar_at(utf8 + start, length - start);
        out[n++] = (letter){litryn_utf8_scalar_of(utf8 + start, bytes), start};
        at = reverse ? start : start + bytes;
    }
    return n;
}

static litryn_u64 seed;

static size_t below(size_t bound)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (size_t)(seed % bound);
}

/* A kind of text: any one of its characters may come next, and one in some hundreds is of others.
 */
typedef struct kind
{
    const char *name, *characters, *seldom;
} kind;

static const kind kinds[] = {
    {"Latin", "abeoabeoabeoabeoabeo  AVfil.", ""},
    {"contexts", "fbofbofAVAVfbaA x|~*", ""},
    {"digits", "1212121212 .*|", ""},
    {"styled", "abeoabeoabeo  AVffiil..12\u0301\u0301\u00ad\t\n*#~~\1\1\1\2\3\4\5\6\7\b\v\f|^^&%",
     ""},
    {"scripts",
     "abeoab  AVfil.12\u03b1\u03b2\u0301\u0301\u05d0\u05d1\u0628\u062a\u0627\u062f\u064e"
     "\U0001f469\u200d\U0001f1e9\U0001f1e9\u1100\u1161\u1161\u00ad\t\n*#~"
     "\1\2\3\4\4\5\5\6\7\b\v\f|",
     ""},
    {"Hebrew",
     "\u05d0\u05d1\u05d0\u05d1\u05d0\u05d1\u05d0\u05d1\u05d0\u05d1\u05d0\u05d1  "
     ".12ab\u0301*\1\2|%",
     ""},
    {"Arabic",
     "\u0628\u062a\u0627\u062f\u0628\u062a\u0627\u062f\u0628\u062a\u0627\u062f\u0628"
     "\u062a\u0627\u062f   \u064e\u064e\u200d*\1\2|",
     ""},
    {"brackets", "abeoab  \u05d0\u05d1\u05d0\u05d1\u03b1.12()()()[][]\u0301*\1\2|", ""},
    {"few brackets",
     "abeoabeoabeo \u05d0\u05d1\u05d0\u05d1\u05d0\u05d1 abeoabeoabeo \u05d0\u05d1\u05d0\u05d1 "
     "abeo.12 \u03b1\u03b2 abeoabeo ()",
     "()[]\u27e8\u27e9\u3008\u3009\u2329\u232a\u202b\u202c\u2067\u2069\u200f\u0f3a\u0f3b\u169b"
     "\u169c|"},
    {"noted", "abeo AAAVffffiiii.12\u0301\u0301\u0301\u0628\u062a\n********#\1\2|", ""},
    {"refused", "abeoabeoabeoabeoabeoabeo   AVfil.12*\1\2|?!", ""},
    {"first lines",
     "abeabeabeoabe  AVffiil..12\u0301\u0301\u0628\u062a\u05d0\u05d1\u00ad\u00ad\t\n*#~~"
     "\1\1\1\2\3\4\5\6\7\b\v\f|&{{{{}}}}",
     ""},
    {"long first lines",
     "abeabeabeabeabeabeabe    AVffiil..12\u0301\u0301\u0628\u062a\u05d0\u05d1\u00ad\1\2\3\4",
     "o|\n*{}"},
};

/* Whether a text of a kind has paragraphs with a first line in a style. */
static bool lined(const kind *k)
{
    return strchr(k->characters, '{') || strchr(k->seldom, '{');
}

static litryn_u32 one_of(const char *characters)
{
    letter all[128];
    return all[below(letters_of(characters, strlen(characters), false, 128, all))].value;
}

static litryn_u32 character_of(const kind *k)
{
    return one_of(*k->seldom && !below(700) ? k->seldom : k->characters);
}

/* ---- Text. ---- */

typedef struct row
{
    litryn_u32 characters[ROW];
    size_t count;
} row;

static void replace(row *r, size_t at, size_t taken, const litryn_u32 *given, size_t count)
{
    CHECK(at + taken <= r->count && r->count - taken + count <= ROW);
    memmove(r->characters + at + count, r->characters + at + taken,
            (r->count - at - taken) * sizeof(*given));
    if (count)
    {
        memcpy(r->characters + at, given, count * sizeof(*given));
    }
    r->count = r->count - taken + count;
}

typedef struct document
{
    fixture f;
    litryn_publishing_report graph; /* Which reads what a paragraph alone has. */
    litryn_typography_result *typography;
    /* Of a paragraph with no first line's style, and in each scope with one. */
    litryn_typography_fragment styles[1 + SCOPES - LINED][STYLES];
    size_t scopes[SCOPES];
} document;

/* Letters in every style, and those that a script follows. */
#define STYLED \
    "one\\strong{two}\\emph{three}x^{up}y^{over}\\format(caps: small){caps}\\strike{struck}" \
    "_{low}z^{high_{low}}z_{low_{low}}"

static bool open_document(document *d)
{
    CHECK(create(&d->f,
                 "\\style(dark, font-weight: 600)\n\\style(large, font-size: 14pt)\n"
                 "\\paginate(p){" STYLED "\\block(tab-stops: [1in]){tabbed}"
                 "\\block(drop-cap: 2){capped}\\block(direction: ltr){directed}"
                 "\\block(first-line-style: dark){" STYLED "}"
                 "\\block(drop-cap: 2, first-line-style: large){" STYLED "}}",
                 0));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), d->f.source, source_id,
                                            d->f.authored, NULL, NULL, &d->graph) == LITRYN_OK &&
          d->graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_typography_request q = request_for(&d->f);
    q.publishing = d->graph.result;
    litryn_typography_resolution resolution;
    CHECK(litryn_typography_resolve(litryn_allocator_system(), &q, &resolution) == LITRYN_OK &&
          resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
    d->typography = resolution.result;
    /* Those of the letters a script follows are left out. */
    static const size_t order[STYLES] = {0, 1, 2, 4, 6, 7, 8, 9, 12, 15};
    static const size_t first[SCOPES] = {0, 16, 17, 18, 19, 35};
    CHECK(litryn_typography_fragment_count(d->typography) == 51);
    for (size_t scope = 0; scope < SCOPES; ++scope)
    {
        const size_t styles = scope && scope < LINED ? 0 : STYLES;
        litryn_typography_fragment one;
        CHECK(litryn_typography_get_fragment(d->typography, first[scope], &one) == LITRYN_OK);
        d->scopes[scope] = one.context;
        for (size_t k = 0; k < styles; ++k)
        {
            CHECK(litryn_typography_get_fragment(
                      d->typography, first[scope] + order[k],
                      &d->styles[scope < LINED ? 0 : 1 + scope - LINED][k]) == LITRYN_OK);
        }
    }
    return true;
}

static void close_document(document *d)
{
    litryn_typography_destroy(d->typography);
    litryn_publishing_report_destroy(&d->graph);
    destroy(&d->f);
}

static bool itemize_row(const document *d, const row *r, litryn_allocator a,
                        litryn_text_itemization **out)
{
    static const litryn_quantity_length width = {{1, 100, false}, {0, 1, false}};
    static unsigned char text[4 * ROW];
    litryn_text_flow_builder b = {.source = d->f.source};
    CHECK(litryn_text_flow_init(&b, a, d->typography) == LITRYN_OK);
    const litryn_typography_fragment *styles = d->styles[0];
    const litryn_typography_fragment *style = styles;
    size_t scope = 0;
    size_t n = 0;
    for (size_t i = 0; i <= r->count; ++i)
    {
        const litryn_u32 c = i < r->count ? r->characters[i] : '~';
        const char *mark = c < 0x7f ? strchr(scope_marks, (int)c) : NULL;
        if (c >= ' ' && !mark && !(c < 0x7f && strchr("*#~", (int)c)))
        {
            n += litryn_utf8_encode_scalar(c, text + n);
            continue;
        }
        CHECK(!n || litryn_text_flow_generated(&b, style, text, n) == LITRYN_OK);
        n = 0;
        if (c == '*' || c == '#')
        {
            const litryn_text_object object = {
                .margin = c == '*' ? LITRYN_TEXT_EDGE_OUTSIDE : LITRYN_TEXT_EDGE_NONE,
                .width = c == '#' ? width : (litryn_quantity_length){{0, 1, false}, {0, 1, false}},
                .notation = (const unsigned char *)""};
            CHECK(litryn_text_flow_inline_object(&b, style, (litryn_authored_origin){0}, &object,
                                                 NULL, 0) == LITRYN_OK);
        }
        else if (c == '\t' || c == '\n')
        {
            CHECK(litryn_text_flow_generated_space(&b, style, c, NULL, 0) == LITRYN_OK);
        }
        else if (mark)
        {
            const size_t next = (size_t)(mark - scope_marks);
            CHECK((next == scope ? litryn_text_flow_boundary(&b)
                                 : litryn_text_flow_rescope(&b, d->scopes[next])) == LITRYN_OK);
            scope = next;
            styles = d->styles[next < LINED ? 0 : 1 + next - LINED];
            style = styles;
        }
        else if (c != '~')
        {
            style = &styles[c < '\t' ? c - 1 : c - 3];
        }
    }
    CHECK(litryn_text_flow_finish(&b) == LITRYN_OK);
    CHECK(litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_text_flow_release(&b);
    *out = b.result;
    return true;
}

/* How many items a text has from paragraph i's on to the next one's: those between the two are of
 * no paragraph. */
static size_t items_from(const litryn_text_itemization_view *v, size_t i)
{
    const size_t next =
        i + 1 < v->paragraph_count ? litryn_text_paragraph_get(v, i + 1).first_item : v->item_count;
    return next - (i ? litryn_text_paragraph_get(v, i).first_item : 0);
}

/* Whether two paragraphs are the same but for their places. */
static bool same_paragraph(const litryn_text_itemization_view *v, size_t i,
                           const litryn_text_itemization_view *w, size_t j)
{
    const litryn_text_paragraph p = litryn_text_paragraph_get(v, i);
    const litryn_text_paragraph q = litryn_text_paragraph_get(w, j);
    litryn_text_cursor c = {0};
    litryn_text_cursor e = {0};
    bool same = p.logical_length == q.logical_length && p.item_count == q.item_count &&
                items_from(v, i) == items_from(w, j) && p.context == q.context &&
                p.record->paragraph_defaults == q.record->paragraph_defaults;
    for (size_t k = 0; same && k < p.item_count; ++k)
    {
        const litryn_text_item x = litryn_text_item_at(v, &c, p.first_item + k);
        const litryn_text_item y = litryn_text_item_at(w, &e, q.first_item + k);
        same = x.kind == y.kind && x.logical_length == y.logical_length && x.context == y.context &&
               x.suppression == y.suppression &&
               (x.kind != LITRYN_TEXT_ITEM_OBJECT ||
                litryn_text_sequence_object_holding(v->chunks, x.logical_start, NULL)->margin ==
                    litryn_text_sequence_object_holding(w->chunks, y.logical_start, NULL)->margin);
    }
    if (same && p.logical_length)
    {
        same = !memcmp(text_at(v, p.logical_start), text_at(w, q.logical_start), p.logical_length);
    }
    return same;
}

/* What of a text's paragraphs another has instead, as one range. */
static litryn_edit_range changed_range(const litryn_text_itemization_view *was,
                                       const litryn_text_itemization_view *now)
{
    size_t start = 0;
    while (start < was->paragraph_count && start < now->paragraph_count &&
           same_paragraph(was, start, now, start))
    {
        ++start;
    }
    size_t end = was->paragraph_count;
    size_t now_end = now->paragraph_count;
    while (end > start && now_end > start && same_paragraph(was, end - 1, now, now_end - 1))
    {
        --end;
        --now_end;
    }
    return (litryn_edit_range){start, end, now_end - start};
}

/* ---- The shaper and its faces. ---- */

typedef struct backend
{
    bool certify; /* Whether its shaper says where a cut is safe, but for text with an x. */
    bool lined;   /* Whether paragraphs may have a first line in a style, and how wide it is. */
    int64_t measure;
    litryn_record_ids *ids;
} backend;

/* A character of no script stays in the face before it; a letter under one accent has its own, and
 * so has a dark o. */
static litryn_result font(void *user, const litryn_typesetting_font_request *q,
                          litryn_typesetting_font *out)
{
    const litryn_u32 c = q->scalars[0].value;
    const bool accented = q->scalar_count == 2 && q->scalars[1].value == 0x301;
    litryn_u64 face = c >= 0x1f000 ? 6 : c >= 0x600 ? 5 : c >= 0x590 ? 4 : c >= 0x370 ? 2 : 1;
    if (c < 0x41 || c == 0x301 || c == 0xad || c == 0x200d)
    {
        face = q->prefer.value ? q->prefer.value : c >= '0' && c <= '9' ? 3 : 1;
    }
    face = accented ? 7 : c == 'o' && q->key.weight == DARK ? 8 : face;
    *out = (litryn_typesetting_font){.found = c != '?', .face = {.value = face}, .token = user};
    return LITRYN_OK;
}

/* Superior letters for some characters, a small capital for one letter. */
static litryn_result script_glyphs(void *user, litryn_typesetting_face face, unsigned position,
                                   const unsigned char *utf8, size_t length, unsigned *out)
{
    (void)user;
    (void)face;
    bool all = true;
    for (size_t i = 0; i < length; ++i)
    {
        all = all && strchr("aeo12 ", utf8[i]) && utf8[i];
    }
    *out = position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT && all
               ? LITRYN_TYPOGRAPHY_FEATURE_SUPS
           : position == LITRYN_TYPESETTING_GLYPHS_SMCP && length == 1 && *utf8 == 'a'
               ? LITRYN_TYPOGRAPHY_FEATURE_SMCP
               : LITRYN_TYPOGRAPHY_FEATURE_COUNT;
    return LITRYN_OK;
}

/* How a character joins: not at all, across itself, to the letter before it, or on both sides. */
typedef enum joining
{
    APART,
    ACROSS,
    BEFORE,
    BOTH
} joining;

static joining joining_of(litryn_u32 c)
{
    return c == 0x628 || c == 0x62a || c == 0x200d                ? BOTH
           : c == 0x627 || c == 0x62f                             ? BEFORE
           : c == 0x64e || c == 0x301 || c == 0xad || c == 0x2060 ? ACROSS
                                                                  : APART;
}

/* How the nearest character beside a run that something does not join across joins, five of them
 * read as HarfBuzz reads them. */
static joining beside(const litryn_typesetting_shape_request *q, bool before)
{
    enum
    {
        READ = 5
    };

    const unsigned char *run = litryn_typesetting_shape_text(q);
    const size_t skipped = q->logical_start - q->context_start;
    letter seen[2 * READ];
    size_t n = before
                   ? letters_of(q->utf8, skipped, true, READ, seen)
                   : letters_of(run + q->logical_length,
                                q->context_length - skipped - q->logical_length, false, READ, seen);
    const litryn_typesetting_text_slice *more = before ? q->pre_context : q->post_context;
    const size_t count = before ? q->pre_context_count : q->post_context_count;
    CHECK(count <= 1);
    n += count ? letters_of(more->bytes, more->length, before, READ - n, seen + n) : 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (joining_of(seen[i].value) != ACROSS)
        {
            return joining_of(seen[i].value);
        }
    }
    return APART;
}

static litryn_result shape(void *user, const litryn_typesetting_shape_request *q,
                           litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    static letter run[ROW];
    static litryn_typesetting_shaper_glyph glyphs[ROW];
    const backend *b = user;
    const bool rtl = q->direction == LITRYN_TYPESETTING_RTL;
    const size_t count =
        letters_of(litryn_typesetting_shape_text(q), q->logical_length, false, ROW, run);
    size_t n = 0;
    joining last = beside(q, true);
    const joining after = beside(q, false);
    bool inside = false; /* Whether what `last` tells of is the run's. */
    bool certified = b->certify;
    litryn_u32 before = 0; /* The last character set, but for those nothing shows of, */
    litryn_u32 second = 0; /* and the one before it. */
    size_t base = 0;       /* Its glyph. */
    size_t reach = 0;      /* Past the last character that decided a ligature. */
    *accepted = true;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_u32 c = run[i].value;
        const joining own = joining_of(c);
        joining next = after;
        for (size_t j = i + 1; j < count; ++j)
        {
            if (joining_of(run[j].value) != ACROSS)
            {
                next = joining_of(run[j].value);
                break;
            }
        }
        *accepted = *accepted && c != '!';
        certified = certified && c != 'x';
        const bool back = own >= BEFORE && last == BOTH;
        const bool on = own == BOTH && next >= BEFORE;
        /* An A after an f is another letter, which no V is kerned with. That kerning is local, safe
         * to concatenate whatever stands before the V. An f reads two letters on: `fbo` changes. */
        const bool pair =
            (before == 'A' && second != 'f' && c == 'V') || (before == 'f' && c == 'l');
        const bool read = before == 'f' || (before == 'b' && second == 'f');
        const bool other = read && c == (before == 'f' ? 'A' : 'o');
        const bool flags = c >= 0x1f1e6 && c < 0x1f200;
        /* An f and an i are a ligature, unless the third character after them is an A. */
        const bool joins = before == 'f' && c == 'i';
        reach = joins ? i + 4 : reach;
        if ((joins && (i + 3 >= count || run[i + 3].value != 'A')) || (flags && before == c))
        {
            glyphs[base].glyph += 1u << 24;
            n = base + 1; /* It reaches over a note between the two. */
            before = flags ? 1 : c;
            second = 0;
            continue;
        }
        glyphs[n] = (litryn_typesetting_shaper_glyph){
            .glyph = c + ((litryn_u64)back << 21) + ((litryn_u64)on << 22) +
                     ((litryn_u64)other << 23) + ((litryn_u64)(q->beginning && !i) << 25) +
                     ((litryn_u64)(q->ending && i + 1 == count) << 26),
            .x_advance = own == ACROSS ? 0 : 500 + (int64_t)q->key.weight,
            .x_offset = (int64_t)q->face.value,
            .cluster_start = run[i].start};
        if (pair)
        {
            glyphs[base].x_advance -= 50;
        }
        if (pair || other || (inside && back))
        {
            glyphs[n].flags |= LITRYN_TYPESETTING_UNSAFE_TO_BREAK;
        }
        if (own >= ACROSS || (inside && last == BOTH) || read || flags || i < reach)
        {
            glyphs[n].flags |= LITRYN_TYPESETTING_UNSAFE_TO_CONCAT;
        }
        if (c != 0x2060)
        {
            second = before;
            before = c;
            base = n;
        }
        ++n;
        if (own != ACROSS)
        {
            last = own;
            inside = true;
        }
    }
    for (size_t i = 0; rtl && i < n / 2; ++i)
    {
        const litryn_typesetting_shaper_glyph g = glyphs[i];
        glyphs[i] = glyphs[n - 1 - i];
        glyphs[n - 1 - i] = g;
    }
    return !*accepted ? LITRYN_OK
                      : emit(sink, glyphs, n, q->face.value == 3 ? 2048 : 1000,
                             certified ? LITRYN_TYPESETTING_CONCAT_SAFETY_VALID : 0);
}

/* ---- Shaping again. ---- */

typedef struct shaped
{
    litryn_text_itemization *input;
    litryn_text_itemization_view text;
    litryn_typesetting_result *result;
    litryn_u64 stamp;
} shaped;

/* A drop cap's lines. */
static litryn_result strut(void *user, size_t paragraph, const litryn_quantity_length *size,
                           litryn_typesetting_strut *out)
{
    (void)user;
    (void)paragraph;
    (void)size;
    *out = (litryn_typesetting_strut){.above = {{5, 36, false}, {0, 1, false}},
                                      .below = {{1, 24, false}, {0, 1, false}},
                                      .leading = {{0, 1, false}, {0, 1, false}}};
    return LITRYN_OK;
}

/* What chooses a first line's end besides its text. */
static litryn_result first_line(void *user, size_t paragraph, litryn_u64 *words, size_t *count)
{
    (void)paragraph;
    words[0] = (litryn_u64)((const backend *)user)->measure;
    *count = 1;
    return LITRYN_OK;
}

static litryn_typesetting_request request_of(const shaped *s, backend *b,
                                             litryn_typesetting_direction direction)
{
    return (litryn_typesetting_request){.itemization = s->input,
                                        .resolve_font = font,
                                        .font_user = b,
                                        .shape = shape,
                                        .shape_user = b,
                                        .script_glyphs = script_glyphs,
                                        .script_glyphs_user = b,
                                        .strut = strut,
                                        .first_line = first_line,
                                        .first_line_user = b,
                                        .direction = direction};
}

static litryn_u64 mixed(litryn_u64 sum, litryn_u64 value)
{
    sum = (sum ^ value) * UINT64_C(0x9e3779b97f4a7c15);
    return sum ^ sum >> 29;
}

/* A probe's first line, so chosen that each record up to the last place tried has a say. A line may
 * end after a space, a tab, a soft hyphen and a line break, at the paragraph's end, and in a word
 * where the letters keep their faces. Of these places it ends at the one with the least sum of the
 * records before it, among those within the measure, or at the first. It has no end where the text
 * styled gives out before a place past the measure, or, with `all`, is not all that can be. */
static litryn_typesetting_first_line line_of(const litryn_typesetting_view *v, size_t i,
                                             int64_t measure, bool all)
{
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(v, i);
    const size_t styled = p.logical_start + p.first_line;
    const size_t paragraph_end = p.logical_start + p.logical_length;
    litryn_typesetting_first_line line = {.paragraph = i};
    litryn_u64 sum = 1;
    litryn_u64 least = UINT64_MAX;
    int64_t advance = 0;
    size_t cluster = p.first_cluster;
    litryn_u32 before = 0;
    bool known = !p.logical_length;
    if (known ||
        (all && styled != paragraph_end &&
         litryn_typesetting_scalar_at(v, litryn_typesetting_scalar_lower(v, styled) - 1).kind !=
             LITRYN_TEXT_ITEM_HARD_BREAK))
    {
        line.styled = known ? 0 : LITRYN_TYPESETTING_FIRST_LINE_NONE;
        return line;
    }
    for (size_t k = p.first_grapheme; !known && k < p.first_grapheme + p.grapheme_count; ++k)
    {
        const litryn_typesetting_grapheme g = litryn_typesetting_grapheme_at(v, k);
        const size_t end = g.logical_start + g.logical_length;
        if (end > styled)
        {
            break;
        }
        for (; cluster < p.first_cluster + p.cluster_count; ++cluster)
        {
            const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(v, cluster);
            if (c.logical_start >= end)
            {
                break;
            }
            const litryn_typesetting_run *run = litryn_typesetting_run_at(v, c.run).record;
            sum = mixed(sum, ((litryn_u64)c.logical_length << 32) + c.flags);
            sum = mixed(sum, (run->face.value << 8) + run->level);
            for (size_t j = c.first_glyph; j < (size_t)c.first_glyph + c.glyph_count; ++j)
            {
                const litryn_typesetting_glyph glyph = litryn_typesetting_glyph_at(v, j);
                sum = mixed(sum, ((litryn_u64)glyph.glyph << 32) + (litryn_u32)glyph.x_advance);
                advance += glyph.x_advance;
            }
        }
        const litryn_u32 c = litryn_typesetting_scalar_at(v, g.first_scalar).value;
        const bool wide = advance > measure;
        const bool last = g.hard_break || end == paragraph_end;
        const bool place = last || c == ' ' || c == '\t' || c == 0xad ||
                           (p.first_line_face_kept && before == 'b' && c == 'e');
        if (place && (wide ? least == UINT64_MAX : sum < least))
        {
            least = sum;
            line.styled = end - p.logical_start;
        }
        known = last || (place && wide);
        line.read = end - p.logical_start;
        before = c;
    }
    line.styled = known ? line.styled : LITRYN_TYPESETTING_FIRST_LINE_NONE;
    return line;
}

/* A text shaped, and its first lines chosen where as much of their paragraphs as shows them is
 * styled, or, with `all`, where all that can be is. `work` has what every shaping of it read, and
 * what the last kept. */
static litryn_result shape_lines(litryn_allocator a, const litryn_typesetting_request *q,
                                 int64_t measure, bool all, litryn_typesetting_report *out,
                                 litryn_typesetting_work *work)
{
    static litryn_typesetting_first_line lines[ROW];
    litryn_result status = litryn_typesetting_shape(a, q, out);
    *work = status == LITRYN_OK ? out->work : (litryn_typesetting_work){0};
    while (status == LITRYN_OK && out->result && out->work.first_line_probes)
    {
        litryn_typesetting_view v;
        CHECK(litryn_typesetting_get(out->result, &v) == LITRYN_OK);
        size_t count = 0;
        for (size_t i = 0; i < v.paragraph_count; ++i)
        {
            if (litryn_typesetting_paragraph_at(&v, i).first_line_probe)
            {
                lines[count++] = line_of(&v, i, measure, all);
            }
        }
        CHECK(count == out->work.first_line_probes);
        litryn_typesetting_result *probed = out->result;
        status = litryn_typesetting_choose(a, q, probed, lines, count, out);
        litryn_typesetting_destroy(probed);
        if (status == LITRYN_OK)
        {
            work->shaper_bytes += out->work.shaper_bytes;
            work->scalars += out->work.scalars;
            work->signed_bytes += out->work.signed_bytes;
            work->analysed += out->work.analysed;
            work->kept_clusters = out->work.kept_clusters;
        }
    }
    return status;
}

/* A script's superior letters are of all its fonts or of none. */
static bool scripts_whole(const litryn_typesetting_result *r)
{
    litryn_typesetting_view v;
    litryn_text_itemization_view text;
    litryn_text_cursor c = {0};
    CHECK(litryn_typesetting_get(r, &v) == LITRYN_OK &&
          litryn_text_itemization_get(v.itemization, &text) == LITRYN_OK);
    for (size_t i = 1; i < v.run_count; ++i)
    {
        const litryn_typesetting_run_view run = litryn_typesetting_run_at(&v, i);
        const litryn_typesetting_key *x = &litryn_typesetting_run_at(&v, i - 1).record->key;
        const litryn_typesetting_key *y = &run.record->key;
        if (run.record->opens || x->position != LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT ||
            y->position != LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT)
        {
            continue;
        }
        const size_t first = litryn_typesetting_scalar_lower(&v, run.logical_start);
        /* A mark goes with the letter it stands on, of another script too. */
        const size_t before = litryn_typesetting_scalar_at(
                                  &v, litryn_typesetting_grapheme_at(
                                          &v, litryn_typesetting_scalar_at(&v, first - 1).grapheme)
                                          .first_scalar)
                                  .item;
        const size_t item = litryn_typesetting_scalar_at(&v, first).item;
        CHECK(item > before + 1 ||
              litryn_text_item_at(&text, &c, before).context !=
                  litryn_text_item_at(&text, &c, item).context ||
              x->features_on == y->features_on);
    }
    return true;
}

/* Whether a row may start with a cluster. */
static bool stands_apart(const litryn_typesetting_view *v, size_t cluster)
{
    const size_t byte = litryn_typesetting_cluster_at(v, cluster).logical_start;
    const size_t i = litryn_typesetting_scalar_lower(v, byte);
    const litryn_typesetting_scalar c = litryn_typesetting_scalar_at(v, i);
    return c.logical_start == byte && c.kind == LITRYN_TEXT_ITEM_TEXT &&
           litryn_typesetting_grapheme_at(v, c.grapheme).first_scalar == i &&
           litryn_shape_apart(litryn_typesetting_scalar_at(v, i - 1).value, c.value);
}

/* Every row of a paragraph of several has records enough: edits leave none ever smaller. Each but
 * the paragraph's first starts apart from the text before it, and one is long only where it could
 * not be cut. */
static bool rows_kept(const litryn_typesetting_result *r)
{
    litryn_typesetting_view v;
    CHECK(litryn_typesetting_get(r, &v) == LITRYN_OK);
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        const size_t first = litryn_shape_rows_paragraph(v.rows, i);
        const size_t end = litryn_shape_rows_paragraph(v.rows, i + 1);
        const litryn_shape_chunk *previous = NULL;
        for (size_t k = first; k < end; ++k)
        {
            const litryn_shape_row *one = litryn_blocks_get(v.rows, k);
            CHECK(one->chunk && one->chunk != previous);
            previous = one->chunk;
            const size_t clusters = one->count[LITRYN_TYPESETTING_CLUSTERS];
            CHECK((end - first == 1 || clusters >= 256) &&
                  !(one->flags & LITRYN_SHAPE_ROW_BEGINS) == (k != first));
            const size_t from = litryn_shape_row_text_at(&v, k).first_cluster;
            CHECK(k == first || stands_apart(&v, from));
            for (size_t j = 512; clusters > 1024 && j <= clusters - 256; ++j)
            {
                CHECK(!stands_apart(&v, from + j));
            }
        }
    }
    return true;
}

/* `now`'s text shaped again from `was`, with the changed paragraphs told or not, and whole: the
 * same, or refused alike. Its first lines are chosen as soon as they show, and from all of their
 * paragraphs' openings. False where they are refused; else `now` has it. With `failing` each
 * allocation fails in turn first, and leaves `was` as it was. */
static bool shape_again(const shaped *was, shaped *now, backend *b, litryn_allocator a,
                        test_allocator_state *state, litryn_typesetting_direction direction,
                        bool told, bool failing, litryn_typesetting_work *work)
{
    litryn_typesetting_request whole = request_of(now, b, direction);
    whole.retain = b->lined;
    litryn_typesetting_report cold;
    litryn_typesetting_work spent;
    /* By the same allocator, whose results alone hold the store's identity together. */
    CHECK(shape_lines(a, &whole, b->measure, true, &cold, &spent) == LITRYN_OK);
    litryn_typesetting_request q = whole;
    litryn_edit_range range = {0, 0, 0};
    q.retain = true;
    q.ids = b->ids;
    q.previous = was->result;
    q.source.stamp = now->stamp;
    if (told && was->result)
    {
        range = changed_range(&was->text, &now->text);
        q.source =
            (litryn_edit_source){now->stamp, was->stamp, &range, 1, fixture_change, NULL, NULL};
    }
    litryn_typesetting_report warm;
    if (failing)
    {
        /* The tab stops the two share stay with the earlier one. */
        CHECK(shape_lines(a, &q, b->measure, false, &warm, &spent) == LITRYN_OK);
        litryn_typesetting_destroy(warm.result);
    }
    const size_t live = state->live_count;
    for (size_t fail = 1;; ++fail)
    {
        state->fail_on_attempt = failing ? state->attempts + fail : 0;
        const litryn_result status = shape_lines(a, &q, b->measure, false, &warm, &spent);
        state->fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            break;
        }
        CHECK(failing && status == LITRYN_ERROR_OUT_OF_MEMORY && state->live_count == live);
    }
    CHECK(!state->metadata_error);
    CHECK(warm.outcome == cold.outcome && warm.paragraph == cold.paragraph &&
          warm.logical_start == cold.logical_start && warm.logical_length == cold.logical_length);
    if (work)
    {
        *work = spent;
    }
    now->result = warm.result;
    if (warm.outcome != LITRYN_TYPESETTING_SHAPED)
    {
        CHECK(!warm.result && !cold.result);
        return false;
    }
    CHECK(litryn_typesetting_equal(warm.result, cold.result));
    CHECK(whole.retain || !litryn_typesetting_origin_at(cold.result, 0));
    CHECK(rows_kept(warm.result) && scripts_whole(warm.result));
    litryn_typesetting_destroy(cold.result);
    return true;
}

static void drop(shaped *s)
{
    litryn_typesetting_destroy(s->result);
    litryn_text_itemization_destroy(s->input);
    *s = (shaped){0};
}

/* A random edit of a text: a character typed or taken out most often, at its start, its end,
 * beside an object or anywhere, a style, an object or the end of a paragraph made another, and a
 * stretch replaced. */
static void edit(row *r, const kind *k)
{
    const char *const alike[] = {"\1\2\3\4\5\6\7\b\v\f", "*#\ufffc",
                                 lined(k) ? scope_marks : "|^&%"};
    litryn_u32 given[64];
    const size_t what = below(16);
    if (what == 14)
    {
        const char *characters = alike[below(sizeof(alike) / sizeof(*alike))];
        letter all[16];
        const size_t count = letters_of(characters, strlen(characters), false, 16, all);
        for (size_t i = below(r->count + 1); i < r->count; ++i)
        {
            for (size_t j = 0; j < count; ++j)
            {
                if (r->characters[i] == all[j].value)
                {
                    r->characters[i] = one_of(characters);
                    return;
                }
            }
        }
    }
    size_t at = below(6);
    at = at == 0 ? 0 : at == 1 ? r->count : below(r->count + 1);
    for (size_t i = what % 4 == 1 ? at : r->count; i < r->count; ++i)
    {
        if (r->characters[i] == '*' || r->characters[i] == '#')
        {
            at = i + below(6);
            at = at < r->count ? at : r->count;
            break;
        }
    }
    size_t taken = what < 6 ? 0 : what < 10 ? 1 : below(what == 15 ? r->count + 1 : 24);
    size_t count = what < 6 ? 1 : what < 10 ? 0 : below(64);
    taken = taken < r->count - at ? taken : r->count - at;
    count = count < ROW - r->count + taken ? count : ROW - r->count + taken;
    for (size_t i = 0; i < count; ++i)
    {
        given[i] = character_of(k);
    }
    replace(r, at, taken, given, count);
}

static bool random_edits(const document *d, const kind *k, size_t length, size_t steps)
{
    static const litryn_typesetting_direction directions[] = {
        LITRYN_TYPESETTING_AUTO, LITRYN_TYPESETTING_LTR, LITRYN_TYPESETTING_RTL};
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    for (size_t round = 0; round < 6; ++round)
    {
        static row texts[2];
        backend b = {.certify = round < 5, .lined = lined(k)};
        const litryn_typesetting_direction direction = directions[round % 3];
        int64_t measured = 0; /* The measure `was` has. */
        shaped was = {0};
        row *r = &texts[0];
        r->count = 0;
        r->characters[r->count++] = b.lined ? one_of("{}") : character_of(k);
        while (r->count < length)
        {
            r->characters[r->count++] = character_of(k);
        }
        for (size_t step = 0; step < steps; ++step)
        {
            shaped now = {.stamp = was.stamp + 1};
            texts[1] = *r;
            if (b.lined && !(step && below(6)))
            {
                b.measure = (int64_t)1000 << below(12); /* Of one letter, or of the longest text. */
            }
            if (step)
            {
                edit(r, k);
            }
            CHECK(itemize_row(d, r, a, &now.input) &&
                  litryn_text_itemization_get(now.input, &now.text) == LITRYN_OK);
            /* What chooses a line besides its paragraph's text is not told. */
            if (shape_again(&was, &now, &b, a, &state, direction,
                            step % 4 != 3 && b.measure == measured, length < 1000 && step % 16 == 5,
                            NULL))
            {
                drop(&was);
                was = now;
                measured = b.measure;
            }
            else
            {
                /* Refused: the last text shaped is edited again. */
                drop(&now);
                *r = texts[1];
            }
        }
        drop(&was);
        CHECK(!state.live_count && !state.metadata_error);
    }
    printf("PASS: %s, %zu characters: edited texts are shaped as whole ones are\n", k->name,
           length);
    return true;
}

/* A script between ordinary runs, with no cuts certified within them. Both runs keep their
 * glyphs across a change of nonjoining letters. A letter that joins, a combining mark and a
 * script turned into ordinary text each need a fresh decision at the edge. */
static bool change_script(const document *d)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    backend b = {0};
    static const row texts[] = {
        {{'a', 'b', 4, '1', 1, 'a', 'b'}, 7},   {{'a', 'b', 4, '2', '1', 1, 'a', 'b'}, 8},
        {{'a', 'b', 4, 'b', 1, 'a', 'b'}, 7},   {{'a', 'b', 4, 0x628, 1, 'a', 'b'}, 7},
        {{'a', 'b', 4, 0x301, 1, 'a', 'b'}, 7}, {{'a', 'b', 4, '1', 1, 'a', 'b'}, 7},
        {{'a', 'b', '1', 'a', 'b'}, 5},
    };
    shaped was = {0};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        shaped now = {.stamp = was.stamp + 1};
        litryn_typesetting_work work;
        CHECK(itemize_row(d, &texts[i], a, &now.input) &&
              litryn_text_itemization_get(now.input, &now.text) == LITRYN_OK);
        CHECK(shape_again(&was, &now, &b, a, &state, LITRYN_TYPESETTING_AUTO, true, true, &work));
        if (i == 1 || i == 2)
        {
            CHECK(work.shaper_calls == 1 && work.kept_clusters == 4);
        }
        drop(&was);
        was = now;
    }
    drop(&was);
    CHECK(!state.live_count && !state.metadata_error);
    puts("PASS: an edited script keeps the ordinary runs whose joining context is unchanged");
    return true;
}

/* A repeated signature keeps the original number even with no numbers left. A fresh shaping
 * must fail without publishing a duplicate or disturbing the old one. */
static bool record_numbers(const document *d)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    const row text = {{'a', 'b', 'c'}, 3};
    shaped now = {0};
    CHECK(itemize_row(d, &text, a, &now.input));
    backend b = {0};
    litryn_record_ids ids = {.next = UINT64_MAX - 1};
    litryn_typesetting_request q = request_of(&now, &b, LITRYN_TYPESETTING_AUTO);
    q.ids = &ids;
    q.retain = true;
    litryn_typesetting_report made = {0};
    CHECK(litryn_typesetting_shape(a, &q, &made) == LITRYN_OK && made.result);
    now.result = made.result;
    const litryn_typesetting_origin *origin = litryn_typesetting_origin_at(now.result, 0);
    CHECK(origin && origin->id == UINT64_MAX && !origin->head.id && !origin->tail.id);
    CHECK(!litryn_typesetting_origin_at(now.result, 1));
    const size_t held = state.live_count;
    made = (litryn_typesetting_report){0};
    CHECK(litryn_typesetting_shape(a, &q, &made) == LITRYN_ERROR_LIMIT && !made.result);
    CHECK(ids.next == UINT64_MAX && state.live_count == held);
    q.previous = now.result;
    CHECK(litryn_typesetting_shape(a, &q, &made) == LITRYN_OK && made.result);
    CHECK(litryn_typesetting_equal(now.result, made.result));
    drop(&now);
    origin = litryn_typesetting_origin_at(made.result, 0);
    CHECK(origin && origin->id == UINT64_MAX);
    litryn_typesetting_destroy(made.result);
    CHECK(!state.live_count && !state.metadata_error);
    return true;
}

/* What a long paragraph is written in: the letters of every other word, and whether all of it but
 * a few letters at each end stands in brackets. */
typedef struct long_text
{
    const char *name;
    litryn_u32 letters[2][4];
    bool held;
} long_text;

static const long_text long_texts[] = {
    {"Latin", {{'a', 'b', 'e', 'o'}, {'a', 'b', 'e', 'o'}}, false},
    {"bracketed Latin", {{'a', 'b', 'e', 'o'}, {'a', 'b', 'e', 'o'}}, true},
    {"Hebrew", {{0x5d0, 0x5d1, 0x5d0, 0x5d1}, {0x5d0, 0x5d1, 0x5d0, 0x5d1}}, false},
    {"Hebrew and numbers", {{0x5d0, 0x5d1, 0x5d0, 0x5d1}, {'1', '2', '1', '2'}}, false},
    {"Latin and Hebrew", {{'a', 'b', 'e', 'o'}, {0x5d0, 0x5d1, 0x5d0, 0x5d1}}, false},
    {"bracketed Hebrew and Greek",
     {{0x5d0, 0x5d1, 0x5d0, 0x5d1}, {0x3b1, 0x3b2, 0x3b1, 0x3b2}},
     true},
};

/* A letter, Enter and Backspace in a long paragraph shape some characters round the change and
 * share the rest, at its start, in its middle and at its end, and so with a drop cap, a short
 * paragraph before it. No more are read for their levels and scripts, whatever the text is written
 * in. With a first line in a style, whose end is chosen in the paragraph's opening, an edit after
 * that shapes no more, and one in it, or one that makes an opening, shapes the opening twice. None
 * copies the text into the paragraph's signature. A shaper that certifies nothing has a paragraph
 * whose words tabs part. */
static bool long_paragraph(const document *d, const long_text *t, bool certify, char scope)
{
    enum
    {
        LONG = 4000,
        FEW = 48,
        OPENING = 1024,
        SIGNED = 1024 /* Of its styles and what else is not its text. */
    };

    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_record_ids ids = {0};
    const bool line = scope == '{' || scope == '}';
    backend b = {.certify = certify, .lined = line, .measure = 20000, .ids = &ids};
    static const size_t places[] = {0, 1, LONG / 2 + 3, LONG - 1, LONG};
    const litryn_u32 opened[] = {'a', (litryn_u32)scope};
    const size_t other = scope != '|'; /* The paragraph before it. */
    const size_t before = 2 * other;
    static row text;
    static row changed;
    text.count = 0;
    while (text.count < LONG)
    {
        /* Words of six letters. */
        text.characters[text.count] = text.count % 7 != 5 ? t->letters[text.count / 7 % 2][below(4)]
                                      : certify           ? ' '
                                                          : '\t';
        ++text.count;
    }
    if (t->held)
    {
        /* No edit here reaches a bracket: the first two letters are not alike. */
        text.characters[0] = t->letters[0][1];
        text.characters[1] = t->letters[0][0];
        text.characters[2] = '(';
        text.characters[LONG - 4] = ')';
    }
    replace(&text, 0, 0, opened, before);
    for (size_t k = 0; k < sizeof(places) / sizeof(*places); ++k)
    {
        /* A letter, a space, Enter, the letter before taken out and the paragraphs joined. */
        for (size_t what = 0; what < 5; ++what)
        {
            const size_t place = places[k];
            const size_t at = before + place;
            const litryn_u32 typed[] = {t->letters[0][1], ' ', line ? (litryn_u32)scope : '|'};
            const bool joins = what == 4;
            const bool opens = line && (place < OPENING || what == 2);
            const size_t few = opens ? 2 * (OPENING + FEW) : line ? 2 * FEW : FEW;
            /* Brackets parted or joined are read again. */
            if ((what == 3 && !place) ||
                ((what == 2 || joins) && (place == 0 || place == LONG || t->held)))
            {
                continue;
            }
            changed = text;
            if (joins)
            {
                replace(&changed, at, 0, &typed[2], 1);
            }
            else if (what < 3)
            {
                replace(&changed, at, 0, &typed[what], 1);
            }
            else
            {
                replace(&changed, at - 1, 1, NULL, 0);
            }
            const row *order[] = {joins ? &changed : &text, joins ? &text : &changed};
            shaped was = {.stamp = 1};
            shaped now = {.stamp = 2};
            litryn_typesetting_work work;
            CHECK(itemize_row(d, order[0], a, &was.input) &&
                  itemize_row(d, order[1], a, &now.input) &&
                  litryn_text_itemization_get(was.input, &was.text) == LITRYN_OK &&
                  litryn_text_itemization_get(now.input, &now.text) == LITRYN_OK);
            CHECK(shape_again(&(shaped){0}, &was, &b, a, &state, LITRYN_TYPESETTING_AUTO, false,
                              false, NULL));
            CHECK(shape_again(&was, &now, &b, a, &state, LITRYN_TYPESETTING_AUTO, true, false,
                              &work));
            const bool kept = opens || work.kept_clusters + 2 * FEW >= LONG;
            const size_t bytes = t == long_texts ? few : 2 * few; /* Of a letter two. */
            const bool little = work.shaper_bytes <= bytes && work.scalars <= few &&
                                work.analysed <= few && work.signed_bytes <= SIGNED;
            if (!little || !kept)
            {
                fprintf(stderr,
                        "%s, edit %zu at %zu after %c: %zu bytes shaped, %zu characters read, %zu "
                        "analysed, %zu bytes signed, %zu clusters kept\n",
                        t->name, what, place, scope, work.shaper_bytes, work.scalars, work.analysed,
                        work.signed_bytes, work.kept_clusters);
            }
            CHECK(little && kept);
            /* A split takes both ends of one shaping. A join takes one from each. This also
             * counts the records copied at a cut through the middle of a row. */
            if (place == LONG / 2 + 3)
            {
                const litryn_typesetting_origin *left =
                    litryn_typesetting_origin_at(was.result, other);
                const litryn_typesetting_origin *right =
                    litryn_typesetting_origin_at(was.result, other + joins);
                const litryn_typesetting_origin *head =
                    litryn_typesetting_origin_at(now.result, other);
                const litryn_typesetting_origin *tail =
                    litryn_typesetting_origin_at(now.result, other + (what == 2));
                CHECK(left && right && head && tail && left->id && right->id && head->id &&
                      tail->id);
                CHECK((left->id != right->id) == joins && (head->id != tail->id) == (what == 2));
                CHECK(head->head.id == left->id && tail->tail.id == right->id);
                CHECK(head->id != left->id && tail->id != right->id);
                /* The two of a split can have letters in common with the text's other end too. */
                const unsigned clusters = LITRYN_TYPESETTING_CLUSTERS;
                const size_t others =
                    what == 2 ? (size_t)head->tail.count[clusters] + tail->head.count[clusters] : 0;
                const size_t held =
                    (size_t)head->head.count[clusters] + tail->tail.count[clusters] + others;
                CHECK(opens ? held + OPENING + 2 * FEW >= LONG : held == work.kept_clusters);
            }
            drop(&was);
            drop(&now);
        }
    }
    CHECK(!state.live_count && !state.metadata_error);
    printf("PASS: an edit of a long paragraph%s, %s, shapes what stands round it, cuts %s\n",
           scope == '|'   ? ""
           : scope == '&' ? " with a drop cap"
           : scope == '{' ? " with a first line in another face"
                          : " with a drop cap and a first line",
           t->name, certify ? "certified" : "at tabs");
    return true;
}

#if LITRYN_TEST_LINEBREAK
static size_t scalars_of(const char *text, utf32_t *out)
{
    letter all[8];
    const size_t n = letters_of(text, strlen(text), false, 8, all);
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = all[i].value;
    }
    return n;
}

/* What a place apart promises of line breaks: the rules find those before it with no more of what
 * follows it than its first character, and those after it with nothing before it. Every character
 * that can stand apart from a space, a tab or an ideograph, between texts the rules read far
 * across. */
static bool places_apart(void)
{
    static const char *const before[] = {
        "",   "a", "(",          "“", "”",  "a”",      "$",      "1,", "א-",     "«",
        "a)", "—", "\U0001f1e9", "ᬓ", "、", "a\u0308", "\u00a0", "/",  "\u200b", "\ufffc"};
    static const char *const after[] = {"",    "a",       "(b", "-b", " -b", ")%", "“b",
                                        "”",   "\u0308b", "你", "1",  "’s",  "!",  "\u200d👩",
                                        "-你", " ”b",     ",5", "—b", "א",   "ー"};

    enum
    {
        HEADS = sizeof(before) / sizeof(*before),
        TAILS = sizeof(after) / sizeof(*after)
    };

    size_t places = 0;
    for (litryn_u32 c = 1; c <= 0x10ffff; ++c)
    {
        for (size_t w = 0; w < 3; ++w)
        {
            static const litryn_u32 last[] = {' ', '\t', 0x4e00};
            if (!litryn_shape_apart(last[w], c))
            {
                continue;
            }
            /* Each character in one pair of texts, and some in all. */
            const size_t all = places++ % 997 ? 1 : (size_t)HEADS * TAILS;
            for (size_t k = 0; k < all; ++k)
            {
                const size_t pair = (places + k) % ((size_t)HEADS * TAILS);
                utf32_t text[16];
                size_t n = scalars_of(before[pair / TAILS], text);
                text[n++] = last[w];
                const size_t at = n;
                text[n++] = c;
                n += scalars_of(after[pair % TAILS], text + n);
                char whole[16];
                char head[16];
                char tail[16];
                set_linebreaks_utf32(text, n, "-strict", whole);
                set_linebreaks_utf32(text, at + 1, "-strict", head);
                set_linebreaks_utf32(text + at, n - at, "-strict", tail);
                CHECK(!memcmp(whole, head, at) && !memcmp(whole + at, tail, n - at));
            }
        }
    }
    CHECK(places > 200000);
    printf("PASS: %zu characters' line breaks are the same with what a place apart parts\n",
           places);
    return true;
}
#endif

typedef struct column_record
{
    unsigned char narrow;
    unsigned short middle;
    litryn_u32 wide;
} column_record;

/* A field's values read back from the column fitted to them, and the bytes each takes: none where
 * they are one value or count on evenly, else what their spread about that needs. */
static void columns_hold_their_values(void)
{
    enum
    {
        COUNT = 300
    };

    static const struct
    {
        litryn_u32 base, step, spread;
        size_t bytes;
    } cases[] = {{7, 0, 0, 0},      {UINT32_MAX - 3, 1, 0, 0}, {500, UINT32_MAX, 0, 0},
                 {90, 0, 200, 1},   {0U - 100, 0, 200, 1},     {4000, 2, 100, 1},
                 {12, 0, 60000, 2}, {12, 0, 3000000000, 4},    {9, 40000, 0, 4}};

    static const litryn_column fields[] = {LITRYN_COLUMN_OF(column_record, narrow),
                                           LITRYN_COLUMN_OF(column_record, middle),
                                           LITRYN_COLUMN_OF(column_record, wide)};
    static column_record records[COUNT];
    const unsigned char *const bytes = (const unsigned char *)records;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        for (litryn_u32 i = 0; i < COUNT; ++i)
        {
            /* The ends stand on the line, so the step fitted is the one written here. */
            const litryn_u32 off =
                i % (COUNT - 1) && cases[k].spread ? i * 7919 % 101 * (cases[k].spread / 100) : 0;
            const litryn_u32 value = cases[k].base + cases[k].step * i + off;
            records[i] = (column_record){(unsigned char)value, (unsigned short)value, value};
        }
        for (size_t f = 0; f < 3; ++f)
        {
            for (size_t first = 0; first < COUNT; first += 149)
            {
                size_t size;
                unsigned char out[4 * COUNT + 4] = {0};
                litryn_column c = litryn_column_fit(bytes, &fields[f], first, COUNT - first, &size);
                c.at = 1;
                CHECK(size <= 4 * (COUNT - first) &&
                      (f != 2 || first || size == cases[k].bytes * COUNT));
                litryn_column_write(out, &c, bytes, &fields[f], first, COUNT - first);
                for (size_t i = first; i < COUNT; ++i)
                {
                    CHECK(litryn_column_at(out, &c, i - first) ==
                          litryn_column_at(bytes, &fields[f], i));
                }
            }
        }
        CHECK(litryn_column_at(bytes, &fields[0], 5) == records[5].narrow &&
              litryn_column_at(bytes, &fields[1], 5) == records[5].middle &&
              litryn_column_at(bytes, &fields[2], 5) == records[5].wide);
    }
    size_t size;
    const litryn_column none = litryn_column_fit(NULL, &fields[2], 0, 0, &size);
    CHECK(!size && !none.stride && !none.mask);
    puts("PASS: a field's values in the fewest bytes, read back");
}

int main(int argc, char **argv)
{
    size_t part = 1;
    size_t parts = 1;
    CHECK(argc < 2 || test_part(argv[1], &part, &parts));
    const size_t less = test_size_reduced() ? 8 : 1;
    document d;
    CHECK(open_document(&d));
    if (part == 1)
    {
        columns_hold_their_values();
        change_script(&d);
        record_numbers(&d);
#if LITRYN_TEST_LINEBREAK
        places_apart();
#endif
        seed = 7;
        static const char scopes[] = "|&{}";
        for (size_t k = 0; scopes[k]; ++k)
        {
            long_paragraph(&d, long_texts, true, scopes[k]);
            long_paragraph(&d, long_texts, false, scopes[k]);
        }
        for (size_t k = 1; k < sizeof(long_texts) / sizeof(*long_texts); ++k)
        {
            long_paragraph(&d, &long_texts[k], true, '|');
            long_paragraph(&d, &long_texts[k], false, '|');
        }
    }
    for (size_t k = 0; k < sizeof(kinds) / sizeof(*kinds); ++k)
    {
        if (k % parts == part - 1)
        {
            seed = 1000003 * (k + 1);
            random_edits(&d, &kinds[k], 12, 1600 / less);
            random_edits(&d, &kinds[k], 200, 800 / less);
            random_edits(&d, &kinds[k], 3000, 160 / less);
        }
    }
    close_document(&d);
    return 0;
}
