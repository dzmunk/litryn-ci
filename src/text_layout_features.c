#include "text_layout_internal.h"

/* Fold only facts about a paragraph's own settings. The story defaults
 * and the page side belong to the particular layout reading this fold. */
litryn_u32 litryn_text_layout_features(const litryn_text_paragraph_record *paragraph)
{
    const litryn_publishing_paragraph *d = paragraph->paragraph_defaults;
    const litryn_composition_spec *p = &paragraph->paragraph_composition;
    litryn_u32 flags = paragraph->lone_placement ? LITRYN_LAYOUT_PLACEMENT : 0u;
    if (d)
    {
        if (d->specified & ((1u << LITRYN_PUBLISHING_HYPHENATE_MIN_WORD) |
                            (1u << LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE) |
                            (1u << LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER) |
                            (1u << LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED)))
        {
            flags |= LITRYN_LAYOUT_WORD_RULES;
        }
        flags |= d->first_line_from_scope ? LITRYN_LAYOUT_FIRST_LINE : 0u;
        flags |= d->drop_cap ? LITRYN_LAYOUT_CAP : 0u;
    }
    if (!p->present)
    {
        if (d && (d->specified & ((1u << LITRYN_PUBLISHING_BALANCE_LINES) |
                                  (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS))))
        {
            flags |= LITRYN_LAYOUT_SCOPED;
        }
        if (d && (paragraph_hyphen_limit(d) ||
                  ((d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ZONE)) &&
                   (d->hyphenate_zone.absolute.numerator || d->hyphenate_zone.em.numerator))))
        {
            flags |= LITRYN_LAYOUT_HYPHEN_SCOPE;
        }
        return flags | LITRYN_LAYOUT_INHERITED;
    }
    if (litryn_composition_validate(p) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return flags | LITRYN_LAYOUT_INVALID;
    }
    flags |= spine_fitting(p) ? LITRYN_LAYOUT_FITTING : 0u;
    flags |= p->justify ? LITRYN_LAYOUT_JUSTIFY : 0u;
    flags |= p->hyphenation ? LITRYN_LAYOUT_HYPHENATE : 0u;
    flags |= litryn_composition_scales_glyphs(p) ? LITRYN_LAYOUT_SCALES : 0u;
    flags |= litryn_composition_spaces_letters(p) ? LITRYN_LAYOUT_SPACES : 0u;
    flags |= litryn_composition_desired(p) ? LITRYN_LAYOUT_DESIRED : 0u;
    flags |= p->letter_spacing[LITRYN_RANGE_DESIRED] ? LITRYN_LAYOUT_LETTERS : 0u;
    flags |= p->protrusion ? LITRYN_LAYOUT_PROTRUSION : 0u;
    if (litryn_composition_line_placement(p, false) || litryn_composition_line_placement(p, true))
    {
        flags |= LITRYN_LAYOUT_PLACEMENT;
    }
    return flags | LITRYN_LAYOUT_SCOPED;
}
