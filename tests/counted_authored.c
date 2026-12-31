/* src/authored.c, every read of an authored record counted (counted_reads.h). */
#include "authored_internal.h"
#include "authored_table_access.h"
#include "counted_reads.h"

#define litryn_authored_table_lookup(table, index) \
    (++test_reads.authored, litryn_authored_table_lookup((table), (index)))
#define litryn_authored_reuse_node(result, handle, out) \
    (++test_reads.authored, litryn_authored_reuse_node((result), (handle), (out)))
#define litryn_authored_reuse_child(result, owner, index, reader, out) \
    (++test_reads.authored, \
     litryn_authored_reuse_child((result), (owner), (index), (reader), (out)))
#define litryn_authored_reuse_entry(result, owner, index, out) \
    (++test_reads.authored, litryn_authored_reuse_entry((result), (owner), (index), (out)))
#define litryn_authored_reuse_origin(result, owner, index, out) \
    (++test_reads.authored, litryn_authored_reuse_origin((result), (owner), (index), (out)))
#include "../src/authored.c"
