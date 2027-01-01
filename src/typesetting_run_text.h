#ifndef LITRYN_TYPESETTING_RUN_TEXT_H
#define LITRYN_TYPESETTING_RUN_TEXT_H
#include "typesetting.h"

#include <string.h>

/* How a paragraph's text falls into runs, each set at once: by these rules the shaper reads it
 * (typesetting.c), and a number in it is read before it is shaped (typesetting_digits.h). */

/* What a character is set by: its typography context, its key there, its level and its script. */
typedef struct litryn_run_text
{
    size_t context;
    const litryn_typesetting_key *key;
    unsigned char level;
    litryn_typesetting_script script;
} litryn_run_text;

/* Whether text in one key goes on in the other as one run: what they say is the same, wherever
 * their strings stand and however their sizes are written. Of two scripts side by side (LANGUAGE
 * §12) each chooses its own glyphs. */
litryn_result litryn_run_keys_go_on(const litryn_typography_result *, litryn_typography_cursor *,
                                    const litryn_run_text *, const litryn_run_text *, bool *out);

/* Whether text goes on with the text before it in one run, faces aside. The same key given twice is
 * that of one context. */
static inline litryn_result litryn_run_goes_on(const litryn_typography_result *typography,
                                               litryn_typography_cursor *contexts,
                                               const litryn_run_text *before,
                                               const litryn_run_text *text, bool *out)
{
    *out = before->level == text->level &&
           !memcmp(before->script.tag, text->script.tag, sizeof(text->script.tag));
    return !*out || before->key == text->key
               ? LITRYN_OK
               : litryn_run_keys_go_on(typography, contexts, before, text, out);
}

/* The font of a grapheme of a run's text, set in the text's key, family and language: one of
 * Common and Inherited characters stays in the family of the grapheme before it there (LANGUAGE
 * "Selection"), whose face is `before`, zero for none. `utf8` is the grapheme's text, which its
 * scalars cover in order. */
litryn_result litryn_run_font(litryn_typesetting_resolve_font_fn, void *user,
                              const litryn_typesetting_shape_request *text,
                              const unsigned char *utf8, const litryn_typesetting_scalar *scalars,
                              size_t count, litryn_typesetting_face before,
                              litryn_typesetting_font *out);

/* A paragraph's items by number, from `first` up to `end`. */
typedef struct litryn_run_items
{
    litryn_text_item (*read)(void *user, size_t);
    void *user;
    size_t first, end;
} litryn_run_items;

/* A prose script (LANGUAGE §12): all the text side by side in its paragraph that one script holds.
 * Its glyphs are chosen for all of it, wherever in it a run stands: one starts where the face
 * changes. */
typedef struct litryn_run_script
{
    size_t body;       /* Its context (litryn_typography_script_body). */
    size_t start, end; /* Its text. */
    bool nested;       /* It holds another: it is synthesized, as the one in it is. */
    bool objects;      /* It holds an object: with inline maths it is synthesized too. */
} litryn_run_script;

/* The script that item i's text is in. */
litryn_result litryn_run_script_of(const litryn_typography_result *, litryn_typography_cursor *,
                                   const litryn_run_items *, size_t i, litryn_run_script *out);

/* The feature by which a face sets all of a script's text in glyphs of its own, FEATURE_COUNT where
 * the script is synthesized. */
litryn_result litryn_run_script_feature(litryn_typesetting_script_glyphs_fn, void *user,
                                        litryn_typesetting_face, unsigned position,
                                        const unsigned char *utf8, size_t length, unsigned *out);
#endif
