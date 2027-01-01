#ifndef LITRYN_DOCUMENT_PAIRS_H
#define LITRYN_DOCUMENT_PAIRS_H

/* Whether two documents are drawn alike. Included by test_pdf_reading.h after what it writes the
 * output with. */

/* Two documents and whether their PDFs are the same bytes. Every pair is tried, those that fail
 * named. */
typedef struct document_pair
{
    const char *name, *spoken, *edge;
    bool same;
} document_pair;

static bool pairs_hold(const char *of, const document_pair *pairs, size_t count)
{
    bool good = true;
    for (size_t i = 0; i < count; ++i)
    {
        bytes a = {0}, b = {0};
        char name[64];
        snprintf(name, sizeof(name), "%s-%s-spoken", of, pairs[i].name);
        bool made = output_of(pairs[i].spoken, name, ".pdf", "--evaluate", &a);
        snprintf(name, sizeof(name), "%s-%s-edge", of, pairs[i].name);
        made = output_of(pairs[i].edge, name, ".pdf", "--evaluate", &b) && made;
        const bool same = made && a.length == b.length && !memcmp(a.data, b.data, a.length);
        if (!made || same != pairs[i].same)
        {
            fprintf(stderr, "%s, %s: %s\n", of, pairs[i].name,
                    !made  ? "not written"
                    : same ? "alike"
                           : "different");
        }
        good = good && made && same == pairs[i].same;
        bytes_free(&a);
        bytes_free(&b);
    }
    return good;
}

#endif
