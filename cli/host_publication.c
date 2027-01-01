#include "host_publication.h"
#include <string.h>

bool litryn_host_same_file(const litryn_platform_status *input, const char *output)
{
    litryn_platform_status out;
    return litryn_platform_status_of(output, &out) && litryn_platform_same_file(input, &out);
}

bool litryn_host_publish(const char *path, const litryn_platform_status *input,
                         const litryn_vector *html)
{
    return !litryn_host_same_file(input, path) &&
           litryn_platform_replace_file(path, html->data, html->length, input, NULL);
}
