#include "test.h"
#include <string.h>

typedef struct test_case
{
    const char *name;
    bool (*run)(void);
} test_case;

/* No argument runs every case but the incremental differential oracle, which
 * --incremental runs alone so the two proceed in parallel. */
int main(int argc, char **argv)
{
    const test_case cases[] = {{"allocator and results", test_allocator},
                               {"arena", test_arena},
                               {"handles and fixed-width types", test_handle},
                               {"vector and byte storage", test_vector},
                               {"version", test_version},
                               {"source public API and differential edits", test_source},
                               {"source representation and limits", test_source_internal},
                               {"lossless streaming lexer", test_lexer},
                               {"lossless structural parser", test_parser},
                               {"incremental full-oracle differential pipeline", test_incremental},
                               {"immutable authored semantic storage", test_authored},
                               {"full authored semantic lowering", test_lowering}};
    const bool incremental = argc == 2 && !strcmp(argv[1], "--incremental");
    if (argc > 2 || (argc == 2 && !incremental))
        return 2;
    size_t failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        if ((cases[i].run == test_incremental) != incremental)
            continue;
        const bool passed = cases[i].run();
        printf("%s: %s\n", passed ? "PASS" : "FAIL", cases[i].name);
        if (!passed)
        {
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}
