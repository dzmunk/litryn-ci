#include "test.h"

#include <string.h>

#include "litryn/version.h"

bool test_version(void)
{
    CHECK(strlen(litryn_version_string()) > 0);
    CHECK(strlen(litryn_build_compiler()) > 0);
    CHECK(strchr(litryn_version_string(), '.') != NULL);
    return true;
}
