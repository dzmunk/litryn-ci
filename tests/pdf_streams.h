/* A PDF as bytes to search, every stream the writer compressed (OUTPUT "PDF output
 * size") inflated in place by core's inflater (pdf.h, held to zlib by its own test): a stream whose
 * dictionary says /FlateDecode and has no /DecodeParms (image samples, a PNG's own data and the
 * cross-reference stream keep their bytes). The /Filter entry is dropped and each length is the
 * inflated one, and each object stream (OUTPUT "PDF file structure") is replaced by its objects,
 * each written "N 0 obj\n<value>endobj\n" where the object stream stood, so the bytes read as
 * objects one after another, as an uncompressed PDF's do apart from the object streams' places. */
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

/* Inflates `packed` by core's inflater into *out (malloc'd, *written bytes). */
static inline bool pdf_streams_decode(const unsigned char *packed, size_t packed_length,
                                      unsigned char **out, size_t *written)
{
    size_t capacity = 4 * packed_length + 64;
    unsigned char *inflated = NULL;
    litryn_result r = LITRYN_ERROR_LIMIT;
    while (r == LITRYN_ERROR_LIMIT)
    {
        free(inflated);
        capacity *= 2;
        inflated = malloc(capacity);
        if (!inflated)
        {
            return false;
        }
        r = litryn_pdf_inflate(packed, packed_length, inflated, capacity, written);
    }
    if (r != LITRYN_OK)
    {
        free(inflated);
        return false;
    }
    *out = inflated;
    return true;
}

/* An unsigned decimal at `at` (before `end`), and where it ends; false for none. */
static inline bool pdf_streams_number(const unsigned char **at, const unsigned char *end,
                                      size_t *value)
{
    const unsigned char *p = *at;
    while (p < end && (*p == ' ' || *p == '\n'))
    {
        ++p;
    }
    if (p == end || *p < '0' || *p > '9')
    {
        return false;
    }
    size_t v = 0;
    for (; p < end && *p >= '0' && *p <= '9'; ++p)
    {
        v = v * 10 + (size_t)(*p - '0');
    }
    *value = v;
    *at = p;
    return true;
}

/* An object stream's objects (ISO 32000-1 7.5.7), `data` its decoded bytes, `dictionary` its
 * dictionary: each written "N 0 obj\n<value>endobj\n", in the stream's order. */
static inline bool pdf_streams_members(litryn_vector *out, const unsigned char *dictionary,
                                       size_t dictionary_length, const unsigned char *data,
                                       size_t count)
{
    const unsigned char *dictionary_end = dictionary + dictionary_length;
    const unsigned char *n_key = pdf_streams_find(dictionary, dictionary_end, "/N ");
    const unsigned char *first_key = pdf_streams_find(dictionary, dictionary_end, "/First ");
    size_t n = 0, first = 0;
    if (!n_key || !first_key ||
        !pdf_streams_number(&(const unsigned char *){n_key + 3}, dictionary_end, &n) ||
        !pdf_streams_number(&(const unsigned char *){first_key + 7}, dictionary_end, &first) ||
        first > count || !n || n > count)
    {
        return false;
    }
    size_t *pairs = malloc(2 * n * sizeof(size_t));
    bool ok = pairs != NULL;
    const unsigned char *at = data;
    for (size_t i = 0; ok && i < 2 * n; ++i)
    {
        ok = pdf_streams_number(&at, data + first, &pairs[i]);
    }
    for (size_t i = 0; ok && i < n; ++i)
    {
        const size_t from = first + pairs[2 * i + 1];
        const size_t to = i + 1 < n ? first + pairs[2 * i + 3] : count;
        char head[32];
        const int length = snprintf(head, sizeof(head), "%zu 0 obj\n", pairs[2 * i]);
        ok = from <= to && to <= count &&
             litryn_vector_append(out, head, (size_t)length) == LITRYN_OK &&
             litryn_vector_append(out, data + from, to - from) == LITRYN_OK &&
             litryn_vector_append(out, "endobj\n", 7) == LITRYN_OK;
    }
    free(pairs);
    return ok;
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
        if (pdf_streams_find(head, begin, "/Type /ObjStm"))
        {
            const unsigned char *object = head;
            while (object > at && object[-1] >= '0' && object[-1] <= '9')
            {
                --object;
            }
            unsigned char *inflated = NULL;
            size_t written = (size_t)(close - begin - 7);
            ok = litryn_vector_append(&staged, at, (size_t)(object - at)) == LITRYN_OK &&
                 (!key || pdf_streams_decode(begin + 7, written, &inflated, &written)) &&
                 pdf_streams_members(&staged, head, (size_t)(begin - head),
                                     inflated ? inflated : begin + 7, written) &&
                 close + 18 <= end && !memcmp(close, "\nendstream\nendobj\n", 18);
            free(inflated);
            at = close + 18;
            continue;
        }
        if (!key || (!samples && pdf_streams_find(head, begin, "/DecodeParms")))
        {
            ok = litryn_vector_append(&staged, at, (size_t)(close - at)) == LITRYN_OK;
        }
        else
        {
            const unsigned char *packed = begin + 7;
            size_t written = 0;
            unsigned char *inflated = NULL;
            const litryn_result r =
                pdf_streams_decode(packed, (size_t)(close - packed), &inflated, &written)
                    ? LITRYN_OK
                    : LITRYN_ERROR_INVALID_ARGUMENT;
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
 * begins; false after the last object. */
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
 * the inflated one (image samples are stored blocks uncompressed) and every object stream's objects
 * in its place: the same objects in the same order with the same bytes, but for the cross-reference
 * stream. */
static inline bool pdf_streams_same_objects(const litryn_vector *expanded,
                                            const litryn_vector *uncompressed)
{
    const unsigned char *a = expanded->data, *b = uncompressed->data;
    const unsigned char *a_end = a + expanded->length, *b_end = b + uncompressed->length;
    /* The first object follows the header's two lines. */
    for (size_t line = 0; line < 2 && a && b; ++line)
    {
        a = pdf_streams_find(a, a_end, "\n");
        b = pdf_streams_find(b, b_end, "\n");
        a = a ? a + 1 : NULL;
        b = b ? b + 1 : NULL;
    }
    if (!a || !b)
    {
        fprintf(stderr, "no first object\n");
        return false;
    }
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
        /* The cross-reference streams differ by the offsets they hold, and compressed by the
         * predictor its rows take. */
        const bool xref = pdf_streams_find(a_body, a_body + a_length, "/Type /XRef") &&
                          pdf_streams_find(b_body, b_body + b_length, "/Type /XRef");
        if (a_id != b_id || (!xref && !pdf_streams_alike(a_body, a_length, b_body, b_length)))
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

/* What a PDF's file structure (OUTPUT "PDF file structure") holds, as pdf_streams_structure reads
 * it. */
typedef struct pdf_streams_file
{
    size_t size;     /* Object numbers: the cross-reference stream's /Size. */
    size_t in_place; /* Objects at an offset, the object streams and the xref stream among them. */
    size_t packed;   /* Objects in object streams. */
    size_t streams;  /* Object streams. */
} pdf_streams_file;

/* The `index`th object of the object stream whose decoded bytes are `data` (dictionary `head`):
 * its number, or SIZE_MAX when it has none. */
static inline size_t pdf_streams_member_number(const unsigned char *head, size_t head_length,
                                               const unsigned char *data, size_t count,
                                               size_t index, size_t *members)
{
    const unsigned char *end = head + head_length;
    const unsigned char *n_key = pdf_streams_find(head, end, "/N ");
    const unsigned char *first_key = pdf_streams_find(head, end, "/First ");
    size_t n = 0, first = 0;
    if (!n_key || !first_key || !pdf_streams_number(&(const unsigned char *){n_key + 3}, end, &n) ||
        !pdf_streams_number(&(const unsigned char *){first_key + 7}, end, &first) || first > count)
    {
        return SIZE_MAX;
    }
    *members = n;
    const unsigned char *at = data;
    size_t number = SIZE_MAX, offset = 0;
    for (size_t i = 0; i <= index && i < n; ++i)
    {
        if (!pdf_streams_number(&at, data + first, &number) ||
            !pdf_streams_number(&at, data + first, &offset))
        {
            return SIZE_MAX;
        }
    }
    return index < n && first + offset <= count ? number : SIZE_MAX;
}

/* Reads a PDF's file structure on its own, by none of the writer's code: `startxref` names the
 * cross-reference stream, the last object, /Type /XRef with /W [1 w 2] and /Size rows (inflated
 * and its PNG Up predictor undone when compressed, as they are otherwise); row 0 is the free
 * list's head (0, 0, 65535); a type 1 row's offset begins "N 0 obj\n" of its own number, at
 * generation 0; a type 2 row names an object stream in place and an index there whose pair names
 * that row's number; every object stream's every object has its type 2 row. False, saying why on
 * stderr, for anything else. */
static inline bool pdf_streams_structure(const unsigned char *data, size_t length,
                                         pdf_streams_file *out)
{
    *out = (pdf_streams_file){0};
    const unsigned char *end = data + length;
    const unsigned char *marker = NULL;
    for (const unsigned char *at = data; (at = pdf_streams_find(at, end, "startxref\n")); ++at)
    {
        marker = at;
    }
    size_t xref = 0;
    const unsigned char *digits = marker ? marker + 10 : NULL;
    if (!marker || !pdf_streams_number(&digits, end, &xref) || xref >= length ||
        (size_t)(end - digits) != 7 || memcmp(digits, "\n%%EOF\n", 7))
    {
        fprintf(stderr, "no startxref naming the cross-reference stream\n");
        return false;
    }
    const unsigned char *self = data + xref, *at = self;
    size_t self_id = 0, size = 0, width = 0, stream_length = 0;
    if (!pdf_streams_number(&at, end, &self_id) || (size_t)(end - at) < 40 ||
        memcmp(at, " 0 obj\n<< /Type /XRef /Size ", 28))
    {
        fprintf(stderr, "the last object is not a cross-reference stream\n");
        return false;
    }
    at += 28;
    const unsigned char *data_start = pdf_streams_find(at, marker, ">>\nstream\n");
    const unsigned char *w_key = pdf_streams_find(at, marker, "/W [1 ");
    const unsigned char *length_key = pdf_streams_find(at, marker, "/Length ");
    if (!pdf_streams_number(&at, end, &size) || size != self_id + 1 || !data_start || !w_key ||
        !length_key || w_key > data_start || length_key > data_start ||
        !pdf_streams_number(&(const unsigned char *){w_key + 6}, end, &width) || !width ||
        width > 8 ||
        !pdf_streams_number(&(const unsigned char *){length_key + 8}, end, &stream_length))
    {
        fprintf(stderr, "the cross-reference stream's dictionary is malformed\n");
        return false;
    }
    const unsigned char *rows_data = data_start + 10;
    if (stream_length > (size_t)(marker - rows_data) ||
        memcmp(rows_data + stream_length, "\nendstream\nendobj\n", 18) ||
        rows_data + stream_length + 18 != marker)
    {
        fprintf(stderr, "the cross-reference stream's length is not its data's\n");
        return false;
    }
    const size_t columns = width + 3;
    const bool predicted = pdf_streams_find(self, data_start, "/Filter /FlateDecode ") != NULL;
    unsigned char *rows = NULL;
    if (predicted)
    {
        char parms[80];
        snprintf(parms, sizeof(parms), "/DecodeParms << /Columns %zu /Predictor 12 >>", columns);
        unsigned char *inflated = NULL;
        size_t written = 0;
        if (!pdf_streams_find(self, data_start, parms) ||
            !pdf_streams_decode(rows_data, stream_length, &inflated, &written) ||
            written != size * (columns + 1))
        {
            free(inflated);
            fprintf(stderr, "the compressed cross-reference stream does not decode\n");
            return false;
        }
        rows = malloc(size * columns);
        if (!rows)
        {
            free(inflated);
            return false;
        }
        unsigned char above[11] = {0};
        for (size_t r = 0; r < size; ++r)
        {
            const unsigned char *in = inflated + r * (columns + 1);
            if (in[0] != 2)
            {
                free(inflated);
                free(rows);
                fprintf(stderr, "row %zu is not PNG's Up\n", r);
                return false;
            }
            for (size_t c = 0; c < columns; ++c)
            {
                above[c] = rows[r * columns + c] = (unsigned char)(in[1 + c] + above[c]);
            }
        }
        free(inflated);
    }
    else
    {
        if (pdf_streams_find(self, data_start, "/DecodeParms") || stream_length != size * columns)
        {
            fprintf(stderr, "the uncompressed cross-reference stream has the wrong rows\n");
            return false;
        }
        rows = malloc(stream_length ? stream_length : 1);
        if (!rows)
        {
            return false;
        }
        memcpy(rows, rows_data, stream_length);
    }
    bool ok = true;
    size_t *seen = calloc(size, sizeof(size_t)); /* Per object stream: members found. */
    if (!seen)
    {
        free(rows);
        return false;
    }
    for (size_t i = 0; ok && i < size; ++i)
    {
        const unsigned char *row = rows + i * columns;
        size_t field = 0;
        for (size_t b = 0; b < width; ++b)
        {
            field = field << 8 | row[1 + b];
        }
        const size_t index = (size_t)row[1 + width] << 8 | row[2 + width];
        if (!i)
        {
            ok = row[0] == 0 && field == 0 && index == 0xffff;
            if (!ok)
            {
                fprintf(stderr, "object 0 is not the free list's head\n");
            }
            continue;
        }
        if (row[0] == 1)
        {
            char head[32];
            const int n = snprintf(head, sizeof(head), "%zu 0 obj\n", i);
            ok = index == 0 && field < length && (size_t)n <= length - field &&
                 !memcmp(data + field, head, (size_t)n);
            if (!ok)
            {
                fprintf(stderr, "object %zu is not at its offset %zu at generation 0\n", i, field);
            }
            ++out->in_place;
            continue;
        }
        if (row[0] != 2 || field >= size)
        {
            fprintf(stderr, "object %zu has type %u\n", i, row[0]);
            ok = false;
            continue;
        }
        /* Its object stream: in place, an object stream, whose index'th object is this one. */
        const unsigned char *stream_row = rows + field * columns;
        size_t stream_at = 0;
        for (size_t b = 0; b < width; ++b)
        {
            stream_at = stream_at << 8 | stream_row[1 + b];
        }
        const unsigned char *object = data + stream_at;
        const unsigned char *open =
            stream_row[0] == 1 ? pdf_streams_find(object, end, ">>\nstream\n") : NULL;
        const unsigned char *close = open ? pdf_streams_find(open, end, "\nendstream") : NULL;
        if (!close || !pdf_streams_find(object, open, "/Type /ObjStm "))
        {
            fprintf(stderr, "object %zu's object stream %zu is not one\n", i, field);
            ok = false;
            continue;
        }
        unsigned char *decoded = NULL;
        size_t decoded_length = (size_t)(close - open - 10);
        const bool filtered = pdf_streams_find(object, open, "/Filter /FlateDecode ") != NULL;
        if (filtered && !pdf_streams_decode(open + 10, decoded_length, &decoded, &decoded_length))
        {
            fprintf(stderr, "object stream %zu does not decode\n", field);
            ok = false;
            continue;
        }
        size_t members = 0;
        const size_t number = pdf_streams_member_number(object, (size_t)(open - object),
                                                        decoded ? decoded : open + 10,
                                                        decoded_length, index, &members);
        free(decoded);
        ok = number == i;
        if (!ok)
        {
            fprintf(stderr, "object %zu is not object %zu of object stream %zu\n", i, index, field);
            continue;
        }
        out->streams += !seen[field];
        seen[field] += 1;
        ++out->packed;
        /* An object stream's members are found once each: the last one found completes it. */
        ok = seen[field] <= members;
    }
    /* Every object stream's every object has its row. */
    for (size_t i = 1; ok && i < size; ++i)
    {
        const unsigned char *row = rows + i * columns;
        if (row[0] != 1)
        {
            continue;
        }
        size_t field = 0;
        for (size_t b = 0; b < width; ++b)
        {
            field = field << 8 | row[1 + b];
        }
        const unsigned char *object = data + field;
        const unsigned char *open = pdf_streams_find(object, end, " 0 obj\n");
        const unsigned char *dictionary_end = open ? pdf_streams_find(open, end, ">>") : NULL;
        if (!dictionary_end || !pdf_streams_find(open, dictionary_end, "/Type /ObjStm "))
        {
            continue;
        }
        const unsigned char *n_key = pdf_streams_find(open, dictionary_end, "/N ");
        size_t members = 0;
        ok = n_key && pdf_streams_number(&(const unsigned char *){n_key + 3}, end, &members) &&
             members == seen[i];
        if (!ok)
        {
            fprintf(stderr, "object stream %zu holds %zu objects, %zu with their rows\n", i,
                    members, seen[i]);
        }
    }
    free(seen);
    free(rows);
    out->size = size;
    return ok;
}

#endif
