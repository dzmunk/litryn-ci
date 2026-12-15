#include "litryn/version.h"

#include "litryn_build_config.h"

const char *litryn_version_string(void)
{
    return LITRYN_VERSION_STRING;
}

const char *litryn_build_compiler(void)
{
    return LITRYN_COMPILER_STRING;
}
