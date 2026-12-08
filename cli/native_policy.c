#include "native_policy.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <unistd.h>

litryn_result litryn_native_read_file(litryn_allocator a, const char *path, size_t cap,
                                      litryn_vector *out, struct stat *metadata)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    struct stat st;
    litryn_result s = LITRYN_OK;
    litryn_vector v = {0};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uintmax_t)st.st_size > cap)
    {
        s = LITRYN_ERROR_LIMIT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&v, a, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve(&v, (size_t)st.st_size);
    }
    while (s == LITRYN_OK && v.length < (size_t)st.st_size)
    {
        ssize_t n = read(fd, (unsigned char *)v.data + v.length, (size_t)st.st_size - v.length);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        v.length += (size_t)n;
    }
    unsigned char extra;
    if (s == LITRYN_OK && read(fd, &extra, 1) != 0)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)close(fd);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
    }
    else
    {
        *out = v;
        *metadata = st;
    }
    return s;
}

bool litryn_native_point_measure(const char *s, litryn_layout_unit *out)
{
    unsigned n = 0;
    if (!*s)
    {
        return false;
    }
    for (; *s; ++s)
    {
        if (*s < '0' || *s > '9' || n > 10000)
        {
            return false;
        }
        n = n * 10 + (unsigned)(*s - '0');
    }
    if (!n || n > 10000)
    {
        return false;
    }
    litryn_quantity v;
    litryn_quantity_outcome outcome;
    if (litryn_quantity_scalar(n, 1, false, &outcome, &v) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    if (litryn_quantity_from_unit(v, LITRYN_QUANTITY_PT, &outcome, &v) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    return litryn_layout_from_length(v.as.length, out) == LITRYN_OK;
}

litryn_result litryn_native_strut(void *u, const litryn_line_geometry_strut_request *q,
                                  litryn_line_geometry_strut *out)
{
    (void)u;
    (void)q;
    litryn_layout_unit above;
    litryn_layout_unit below;
    if (!litryn_native_point_measure("10", &above) || !litryn_native_point_measure("3", &below))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_line_geometry_strut){above, below};
    return LITRYN_OK;
}

litryn_result litryn_native_spacing(void *u, const litryn_block_layout_spacing_request *q,
                                    litryn_block_layout_spacing *out)
{
    unsigned heading = 0;
    if (u != NULL)
    {
        litryn_text_itemization_view view;
        const litryn_result s = litryn_text_itemization_get(u, &view);
        if (s != LITRYN_OK || q->input_paragraph >= view.paragraph_count)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        heading = view.paragraphs[q->input_paragraph].heading_level;
    }
    litryn_layout_unit after;
    if (!litryn_native_point_measure("6", &after))
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Use the existing exact 6pt prose gap as the native heading rhythm. */
    *out = (litryn_block_layout_spacing){heading ? after * 2 : 0, after};
    return LITRYN_OK;
}
