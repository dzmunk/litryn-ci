#include "host_publication.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool litryn_host_same_file(const struct stat *input, const char *output)
{
    struct stat out;
    return stat(output, &out) == 0 && input->st_dev == out.st_dev && input->st_ino == out.st_ino;
}

bool litryn_host_publish(const char *path, const struct stat *input, const litryn_vector *html)
{
    if (strlen(path) > 4000 || litryn_host_same_file(input, path))
    {
        return false;
    }
    char temporary[4096];
    (void)snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX", path);
    const int fd = mkstemp(temporary);
    if (fd < 0)
    {
        return false;
    }
    /* A published output is an ordinary file, not mkstemp's private temporary. */
    const mode_t mask = umask(0);
    (void)umask(mask);
    size_t offset = 0;
    bool ok = fchmod(fd, (mode_t)0666 & ~mask) == 0;
    while (ok && offset < html->length)
    {
        const ssize_t n =
            write(fd, (const unsigned char *)html->data + offset, html->length - offset);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            ok = false;
            break;
        }
        offset += (size_t)n;
    }
    if (ok && fsync(fd) != 0)
    {
        ok = false;
    }
    if (close(fd) != 0)
    {
        ok = false;
    }
    if (ok && (litryn_host_same_file(input, path) || rename(temporary, path) != 0))
    {
        ok = false;
    }
    if (!ok)
    {
        (void)unlink(temporary);
    }
    return ok;
}
