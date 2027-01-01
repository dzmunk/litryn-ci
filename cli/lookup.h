#ifndef LITRYN_LOOKUP_H
#define LITRYN_LOOKUP_H
#include "json.h"

int litryn_lookup_command(int argc, char **argv);
/* No arguments give the card and the full catalogue. An unknown command or option leaves
 * an explanation in the answer and returns false. */
bool litryn_lookup(litryn_json_writer *, const char *name, const char *option);
#endif
