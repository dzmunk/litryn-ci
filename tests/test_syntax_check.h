#ifndef LITRYN_TEST_SYNTAX_CHECK_H
#define LITRYN_TEST_SYNTAX_CHECK_H
#include "syntax_internal.h"
litryn_syntax_node_record test_syntax_record(const litryn_syntax_tree *tree, size_t id);
/* Expensive private test checks; no release-library traversal cost. */
bool test_syntax_check(const litryn_syntax_tree *tree, const litryn_source *source,
                       const litryn_token_stream *tokens, const void *bytes, size_t length);
bool test_syntax_equal(const litryn_syntax_tree *a, const litryn_syntax_tree *b);
#endif
