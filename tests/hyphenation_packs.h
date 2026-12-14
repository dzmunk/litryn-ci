#ifndef LITRYN_TEST_HYPHENATION_PACKS_H
#define LITRYN_TEST_HYPHENATION_PACKS_H
#include "hyphenation_liang.h"

/* The release's en-us and da packs and Thai word list (dependencies/hyphenation/packs; with ALL,
 * every pack and word list), compiled into the test (cmake/Tests.cmake,
 * litryn_test_hyphenation_packs), which a registry reads through this loader as a host reads its
 * files: every other language and script has none. */
litryn_result test_hyphenation_load(void *user, const char *file, size_t length,
                                    litryn_vector *bytes, litryn_hyphenation_liang_supply *out);
/* One registry for the test's process, of the system allocator, made on first use. */
litryn_hyphenation_liang_registry *test_hyphenation(void);
/* Pack i's language and bytes, for i below test_hyphenation_pack_count(). */
size_t test_hyphenation_pack_count(void);
const char *test_hyphenation_pack(size_t i, const unsigned char **bytes, size_t *length);
/* The registry a test composes with: the packs where the test is built with them, NULL (no
 * language has any) where it is built without the pattern provider. */
#ifdef LITRYN_TEST_PACKS
#define TEST_HYPHENATION test_hyphenation()
#else
#define TEST_HYPHENATION NULL
#endif
#endif
