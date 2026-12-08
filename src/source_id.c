#include "litryn/source_id.h"

bool litryn_source_id_is_valid(litryn_source_id id)
{
    return id.value != 0;
}

bool litryn_source_id_equal(litryn_source_id left, litryn_source_id right)
{
    return left.value == right.value;
}
