/* The capture of an empty body counts both its syntax and the bytes it inspects.
 * Its last comment keeps its line ending. */
static bool empty_stop_reads(void)
{
    static const char source[] = "\\paginate(text){\r\n  -- keep\r\n    }";
    const size_t start = sizeof("\\paginate(text){") - 1;
    const size_t at = sizeof("\\paginate(text){\r\n  -- keep\r\n") - 1;
    fixture f;
    CHECK(build_fixture(&f, source, sizeof(source) - 1));
    size_t line = SIZE_MAX;
    bool found = false;
    litryn_authored_edit_measurement work = {0};
    litryn_general_reads reads = {.records = SIZE_MAX, .bytes = SIZE_MAX, .work = &work};
    CHECK(litryn_general_edit_empty_stop(f.source, 1, f.syntax, start, start, &line, &found,
                                         &reads) == LITRYN_OK &&
          found && line == at && !reads.limited);
    const size_t records = work.syntax_records_inspected;
    const size_t bytes_read = work.context_bytes_inspected;
    CHECK(records && bytes_read);
    for (unsigned i = 0; i < 3; ++i)
    {
        work = (litryn_authored_edit_measurement){0};
        reads = (litryn_general_reads){
            .records = records - (i == 1), .bytes = bytes_read - (i == 2), .work = &work};
        line = SIZE_MAX;
        const litryn_result r = litryn_general_edit_empty_stop(f.source, 1, f.syntax, start, start,
                                                               &line, &found, &reads);
        CHECK(i ? r == LITRYN_ERROR_LIMIT && reads.limited
                : r == LITRYN_OK && found && line == at && !reads.limited);
        CHECK(work.syntax_records_inspected <= reads.records &&
              work.context_bytes_inspected <= reads.bytes);
    }
    CHECK(litryn_general_edit_empty_stop(f.source, 2, f.syntax, start, start, &line, &found,
                                         NULL) == LITRYN_ERROR_REVISION_MISMATCH &&
          !found);
    destroy_fixture(&f);
    return true;
}

/* The word beside the caret is enough to rule out an empty body. No comment on an
 * earlier line has to be read. */
static bool text_beside_stop(void)
{
    static const char opening[] = "\\paginate(text){\n";
    static const char comment[] = "-- kept\n";
    static const char words[] = "Words}";
    char text[sizeof(opening) + 64 * sizeof(comment) + sizeof(words)];
    memcpy(text, opening, sizeof(opening) - 1);
    litryn_authored_edit_measurement first = {0};
    for (size_t n = 1; n <= 64; n *= 8)
    {
        size_t used = sizeof(opening) - 1;
        for (size_t i = 0; i < n; ++i)
        {
            memcpy(text + used, comment, sizeof(comment) - 1);
            used += sizeof(comment) - 1;
        }
        memcpy(text + used, words, sizeof(words));
        fixture f;
        CHECK(build_fixture(&f, text, used + sizeof(words) - 1));
        litryn_authored_edit_measurement work = {0};
        litryn_general_reads reads = {.records = SIZE_MAX, .bytes = SIZE_MAX, .work = &work};
        size_t line = SIZE_MAX;
        bool found = true;
        CHECK(litryn_general_edit_empty_stop(f.source, 1, f.syntax, used + 3, used + 3, &line,
                                             &found, &reads) == LITRYN_OK &&
              !found && !reads.limited && work.syntax_records_inspected &&
              work.context_bytes_inspected);
        if (n == 1)
        {
            first = work;
        }
        CHECK(work.syntax_records_inspected == first.syntax_records_inspected &&
              work.context_bytes_inspected == first.context_bytes_inspected);
        destroy_fixture(&f);
    }
    return true;
}

static bool blankline_syntax(void)
{
    CHECK(empty_stop_reads() && text_beside_stop());

    static const struct
    {
        const char *source;
        size_t markers;
        size_t texts;
        bool diagnosed;
    } cases[] = {
        {"\\blankline()", 1, 0, false},
        {"\\blankline()\\blankline()", 2, 0, false},
        {"\n\n\\blankline()\n\n\n\\blankline()\n", 2, 0, false},
        {"First.\\blankline()Last.", 1, 2, false},
        {"\\blankline \t(\r\n )", 1, 1, false},
        {"\\blankline(\n-- [kept]\n)", 1, 0, false}, /* Empty options mean nothing. */
        {"\\blankline", 1, 0, false},
        {"\\blankline(3)", 1, 0, true},
        {"\\blankline(count: 3)", 1, 0, true},
        {"\\blankline(]", 1, 0, true},
        {"\\blankline{kept}", 1, 1, true},
        {"\\blankline() {kept}", 1, 1, true},
        /* A stop in inline text has no place: its bytes stand there. */
        {"\\strong{\\blankline{kept}}", 0, 1, true},
        {"\\strong{\\blankline()}", 0, 0, false},
        {"\\namespace.blankline", 0, 0, false},
        {"\\blanklines", 0, 0, false},
        {"\\Blankline", 0, 0, false},
        {"--[[ \\blankline() ]]", 0, 0, false},
        {"\\lua{print('\\blankline()')}", 0, 0, false},
        {"\\foo(\"\\\\blankline()\")", 0, 0, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, cases[i].source, strlen(cases[i].source)));
        CHECK(oracle_equal(&f, cases[i].source, strlen(cases[i].source)));
        if (authored_core_count(f.authored, LITRYN_AUTHORED_CORE_BLANKLINE) != cases[i].markers)
            fprintf(stderr, "blankline syntax case=%zu source=%s\n", i, cases[i].source);
        CHECK(authored_core_count(f.authored, LITRYN_AUTHORED_CORE_BLANKLINE) == cases[i].markers);
        CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_TEXT) == cases[i].texts);
        CHECK((litryn_syntax_tree_diagnostic_count(f.syntax) != 0) == cases[i].diagnosed);
        if (cases[i].diagnosed && cases[i].markers && cases[i].texts == 1)
        {
            bool body_retained = false;
            for (litryn_authored_handle handle = litryn_authored_handle_null();
                 litryn_authored_result_next_node(f.authored, &handle);)
            {
                litryn_authored_node_info info;
                CHECK(litryn_authored_result_node(f.authored, handle, &info) == LITRYN_OK);
                if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                    continue;
                litryn_authored_construct_info construct;
                CHECK(litryn_authored_result_construct(f.authored, handle, &construct) ==
                      LITRYN_OK);
                if (construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE)
                    continue;
                for (size_t e = 0; e < info.entry_count; ++e)
                {
                    litryn_authored_entry entry;
                    CHECK(litryn_authored_result_entry(f.authored, handle, e, &entry) == LITRYN_OK);
                    if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    {
                        litryn_authored_handle paragraph;
                        litryn_authored_handle text;
                        CHECK(sole_child(f.authored, entry.target, LITRYN_AUTHORED_PARAGRAPH,
                                         &paragraph));
                        CHECK(sole_child(f.authored, paragraph, LITRYN_AUTHORED_TEXT, &text));
                        body_retained = true;
                    }
                }
            }
            CHECK(body_retained);
        }
        destroy_fixture(&f);
    }
    return true;
}
