#ifndef LITRYN_HOST_PUBLICATION_H
#define LITRYN_HOST_PUBLICATION_H
#include "litryn/vector.h"
#include <sys/stat.h>
bool litryn_host_same_file(const struct stat *, const char *);
bool litryn_host_publish(const char *, const struct stat *, const litryn_vector *);
#endif
