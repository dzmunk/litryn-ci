#ifndef LITRYN_HOST_PUBLICATION_H
#define LITRYN_HOST_PUBLICATION_H
#include "litryn/vector.h"
#include "platform.h"
bool litryn_host_same_file(const litryn_platform_status *, const char *);
bool litryn_host_publish(const char *, const litryn_platform_status *, const litryn_vector *);
#endif
