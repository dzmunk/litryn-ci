/* A PDF as bytes to search, every stream the writer compressed (OUTPUT "PDF output
 * size") inflated in place by core's inflater (pdf.h, held to zlib by its own test): a stream whose
 * dictionary says /FlateDecode and has no /DecodeParms (image samples and a PNG's own data keep
 * their bytes). The /Filter entry is dropped and each length is the inflated one, so the bytes
 * read as an uncompressed PDF (litryn_text_svg_limits.uncompressed) apart from cross-reference
 * offsets. */
#ifndef LITRYN_TEST_PDF_STREAMS_H
#define LITRYN_TEST_PDF_STREAMS_H

#include "litryn/vector.h"
#include "pdf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline const unsigned char *pdf_streams_find(const unsigned char *at,
                                                    const unsigned char *end, const char *needle)
{
    const size_t n = strlen(needle);
    for (; at + n <= end; ++at)
    {
        if (!memcmp(at, needle, n))
        {
            return at;
        }
    }
    return NULL;
}

typedef struct pdf_streams_length
{
    unsigned long id;
    size_t value;
} pdf_streams_length;

static inline int pdf_streams_length_order(const void *a, const void *b)
{
    const unsigned long x = ((const pdf_streams_length *)a)->id;
    const unsigned long y = ((const pdf_streams_length *)b)->id;
    return (x > y) - (x < y);
}

/* `bytes`, the digits of `value` in place of the number after the dictionary's "/Length " (an
 * inline length), appended; an indirect one is noted in *lengths instead. */
static inline bool pdf_streams_dictionary(litryn_vector *out, const unsigned char *bytes,
                                          size_t count, size_t value, pdf_streams_length **lengths,
                                          size_t *length_count)
{
    const unsigned char *key = NULL;
    for (const unsigned char *p = bytes; p + 8 <= bytes + count; ++p)
    {
        key = memcmp(p, "/Length ", 8) ? key : p;
    }
    if (!key)
    {
        return litryn_vector_append(out, bytes, count) == LITRYN_OK;
    }
    const unsigned char *digits = key + 8, *after = digits;
    while (after < bytes + count && *after >= '0' && *after <= '9')
    {
        ++after;
    }
    if (after + 4 <= bytes + count && !memcmp(after, " 0 R", 4))
    {
        pdf_streams_length *grown = realloc(*lengths, (*length_count + 1) * sizeof(**lengths));
        if (!grown)
        {
            return false;
        }
        *lengths = grown;
        grown[(*length_count)++] =
            (pdf_streams_length){strtoul((const char *)digits, NULL, 10), value};
        return litryn_vector_append(out, bytes, count) == LITRYN_OK;
    }
    char number[32];
    const int n = snprintf(number, sizeof(number), "%zu", value);
    return litryn_vector_append(out, bytes, (size_t)(digits - bytes)) == LITRYN_OK &&
           litryn_vector_append(out, number, (size_t)n) == LITRYN_OK &&
           litryn_vector_append(out, after, (size_t)(bytes + count - after)) == LITRYN_OK;
}

/* *in with each noted length object ("N 0 obj\n<digits>\nendobj") holding its new value, into
 * *out (initialized here). */
static inline bool pdf_streams_lengths(const litryn_vector *in, pdf_streams_length *lengths,
                                       size_t count, litryn_vector *out)
{
    if (litryn_vector_init(out, litryn_allocator_system(), 1, 1) != LITRYN_OK)
    {
        return false;
    }
    if (count)
    {
        qsort(lengths, count, sizeof(*lengths), pdf_streams_length_order);
    }
    const unsigned char *data = in->data, *end = data + in->length, *at = data;
    for (const unsigned char *open = data; (open = pdf_streams_find(open, end, " 0 obj\n"));)
    {
        const unsigned char *id = open, *body = open + 7, *digits = body;
        while (id > data && id[-1] >= '0' && id[-1] <= '9')
        {
            --id;
        }
        while (digits < end && *digits >= '0' && *digits <= '9')
        {
            ++digits;
        }
        open = body;
        const pdf_streams_length wanted = {strtoul((const char *)id, NULL, 10), 0};
        const pdf_streams_length *found =
            count && digits > body && digits + 7 <= end && !memcmp(digits, "\nendobj", 7)
                ? bsearch(&wanted, lengths, count, sizeof(*lengths), pdf_streams_length_order)
                : NULL;
        if (found)
        {
            char number[32];
            const int n = snprintf(number, sizeof(number), "%zu", found->value);
            if (litryn_vector_append(out, at, (size_t)(body - at)) != LITRYN_OK ||
                litryn_vector_append(out, number, (size_t)n) != LITRYN_OK)
            {
                return false;
            }
            at = digits;
        }
    }
    return litryn_vector_append(out, at, (size_t)(end - at)) == LITRYN_OK;
}

/* *out (initialized here) holds the expanded bytes, each inflated stream's length (inline or its
 * length object) its new one; false when a stream does not inflate. With `samples`, image
 * samples (/DecodeParms) are inflated too, for comparing two PDFs. */
static inline bool pdf_streams_inflate(const unsigned char *data, size_t length, bool samples,
                                       litryn_vector *out)
{
    static const char filter[] = "/Filter /FlateDecode ";
    litryn_vector staged;
    if (litryn_vector_init(&staged, litryn_allocator_system(), 1, 1) != LITRYN_OK)
    {
        return false;
    }
    pdf_streams_length *lengths = NULL;
    size_t length_count = 0;
    bool ok = true;
    const unsigned char *end = data + length, *at = data;
    while (ok)
    {
        const unsigned char *begin = pdf_streams_find(at, end, "stream\n");
        const unsigned char *close = begin ? pdf_streams_find(begin, end, "\nendstream") : NULL;
        if (!close)
        {
            break;
        }
        const unsigned char *head = begin;
        while (head > at && memcmp(head, " 0 obj\n", 7))
        {
            --head;
        }
        const unsigned char *key = pdf_streams_find(head, begin, filter);
        if (!key || (!samples && pdf_streams_find(head, begin, "/DecodeParms")))
        {
            ok = litryn_vector_append(&staged, at, (size_t)(close - at)) == LITRYN_OK;
        }
        else
        {
            const unsigned char *packed = begin + 7;
            const size_t packed_length = (size_t)(close - packed);
            size_t capacity = 4 * packed_length + 64, written = 0;
            unsigned char *inflated = NULL;
            litryn_result r = LITRYN_ERROR_LIMIT;
            while (r == LITRYN_ERROR_LIMIT)
            {
                free(inflated);
                capacity *= 2;
                inflated = malloc(capacity);
                if (!inflated)
                {
                    break;
                }
                r = litryn_pdf_inflate(packed, packed_length, inflated, capacity, &written);
            }
            /* The dictionary without its filter, then the data. */
            const size_t skip = sizeof(filter) - 1;
            unsigned char *dictionary = inflated ? malloc((size_t)(packed - at)) : NULL;
            if (dictionary)
            {
                memcpy(dictionary, at, (size_t)(key - at));
                memcpy(dictionary + (key - at), key + skip, (size_t)(packed - key) - skip);
            }
            ok = r == LITRYN_OK && dictionary &&
                 pdf_streams_dictionary(&staged, dictionary, (size_t)(packed - at) - skip, written,
                                        &lengths, &length_count) &&
                 litryn_vector_append(&staged, inflated, written) == LITRYN_OK;
            free(dictionary);
            free(inflated);
        }
        ok = ok && litryn_vector_append(&staged, close, 10) == LITRYN_OK;
        at = close + 10;
    }
    ok = ok && litryn_vector_append(&staged, at, (size_t)(end - at)) == LITRYN_OK;
    ok = ok && pdf_streams_lengths(&staged, lengths, length_count, out);
    free(lengths);
    litryn_vector_destroy(&staged);
    return ok;
}

static inline bool pdf_streams_expand(const unsigned char *data, size_t length, litryn_vector *out)
{
    return pdf_streams_inflate(data, length, false, out);
}

/* One object at `at` ("N 0 obj\n" ... "endobj\n"): its number, its body, and where the next
 * begins; false at the cross-reference table. */
static inline bool pdf_streams_object(const unsigned char **at, const unsigned char *end,
                                      unsigned long *id, const unsigned char **body, size_t *length)
{
    const unsigned char *p = *at;
    if (p >= end || *p < '0' || *p > '9')
    {
        return false;
    }
    *id = strtoul((const char *)p, NULL, 10);
    const unsigned char *open = pdf_streams_find(p, end, " 0 obj\n");
    const unsigned char *close = open ? pdf_streams_find(open, end, "endobj\n") : NULL;
    if (!close)
    {
        return false;
    }
    /* A stream's data may hold "endobj\n": the object ends after its "\nendstream". */
    const unsigned char *data = pdf_streams_find(open, close, ">>\nstream\n");
    if (data)
    {
        const unsigned char *ended = pdf_streams_find(data, end, "\nendstream\nendobj\n");
        close = ended ? ended + 11 : close;
    }
    *body = open + 7;
    *length = (size_t)(close - *body);
    *at = close + 7;
    return true;
}

/* Two objects' bodies alike but for X-4's document identifier after "uuid:" (a digest of the
 * bytes written before it, which compression changes). */
static inline bool pdf_streams_alike(const unsigned char *a, size_t a_length,
                                     const unsigned char *b, size_t b_length)
{
    size_t i = 0, k = 0;
    while (i < a_length && k < b_length)
    {
        if (i >= 5 && k >= 5 && !memcmp(a + i - 5, "uuid:", 5) && !memcmp(b + k - 5, "uuid:", 5))
        {
            while (i < a_length && (strchr("0123456789abcdef-", a[i]) && a[i]))
            {
                ++i;
            }
            while (k < b_length && (strchr("0123456789abcdef-", b[k]) && b[k]))
            {
                ++k;
            }
            continue;
        }
        if (a[i++] != b[k++])
        {
            return false;
        }
    }
    return i == a_length && k == b_length;
}

/* A compressed PDF is the uncompressed one object by object, every stream inflated with its length
 * the inflated one (image samples are stored blocks uncompressed): the same objects in the same
 * order with the same bytes. */
static inline bool pdf_streams_same_objects(const litryn_vector *expanded,
                                            const litryn_vector *uncompressed)
{
    const unsigned char *a = expanded->data, *b = uncompressed->data;
    const unsigned char *a_end = a + expanded->length, *b_end = b + uncompressed->length;
    a = pdf_streams_find(a, a_end, "\n1 0 obj\n");
    b = pdf_streams_find(b, b_end, "\n1 0 obj\n");
    if (!a || !b)
    {
        fprintf(stderr, "no first object\n");
        return false;
    }
    ++a;
    ++b;
    size_t objects = 0;
    for (;;)
    {
        unsigned long a_id, b_id;
        const unsigned char *a_body, *b_body;
        size_t a_length, b_length;
        const bool more = pdf_streams_object(&a, a_end, &a_id, &a_body, &a_length);
        if (more != pdf_streams_object(&b, b_end, &b_id, &b_body, &b_length))
        {
            fprintf(stderr, "after %zu objects, one PDF has more\n", objects);
            return false;
        }
        if (!more)
        {
            return objects > 0;
        }
        if (a_id != b_id || !pdf_streams_alike(a_body, a_length, b_body, b_length))
        {
            fprintf(stderr, "object %lu differs expanded from uncompressed\n", a_id);
            return false;
        }
        ++objects;
    }
}

static inline bool pdf_streams_same(const litryn_vector *compressed,
                                    const litryn_vector *uncompressed)
{
    litryn_vector a = {0}, b = {0};
    const bool made = pdf_streams_inflate(compressed->data, compressed->length, true, &a) &&
                      pdf_streams_inflate(uncompressed->data, uncompressed->length, true, &b);
    const bool same = made && pdf_streams_same_objects(&a, &b);
    litryn_vector_destroy(&a);
    litryn_vector_destroy(&b);
    return same;
}

#endif
