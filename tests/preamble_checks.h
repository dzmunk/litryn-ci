#ifndef LITRYN_PREAMBLE_CHECKS_H
#define LITRYN_PREAMBLE_CHECKS_H

static litryn_result preamble_piece(void *user, const unsigned char *bytes, size_t length)
{
    size_t *count = user;
    if (bytes == NULL || length != 1)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    ++*count;
    return LITRYN_OK;
}

static bool preamble_source(fixture *f, const char *source, unsigned mode)
{
    const size_t length = strlen(source);
    const bool bom = length >= 3 && memcmp(source, "\xef\xbb\xbf", 3) == 0;
    if (mode >= 2 && bom)
    {
        size_t pieces = 0;
        CHECK(litryn_source_visit(f->source, litryn_source_revision(f->source), 0, 3,
                                  preamble_piece, &pieces) == LITRYN_OK &&
              pieces == 3);
    }
    if (mode == 3)
    {
        const litryn_u64 revision = litryn_source_revision(f->source);
        CHECK(litryn_source_compact(f->source, revision) == LITRYN_OK &&
              litryn_source_revision(f->source) == revision);
    }
    unsigned char bytes[4096];
    CHECK(length <= sizeof(bytes) &&
          litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length, bytes) ==
              LITRYN_OK &&
          memcmp(bytes, source, length) == 0);
    litryn_authored_handle root;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_root_content(f->authored, &root) == LITRYN_OK &&
          litryn_authored_result_node(f->authored, root, &info) == LITRYN_OK);
    bool whole = false;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_origin(f->authored, root, i, &origin) == LITRYN_OK);
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            CHECK(origin.start == 0 && origin.length == length);
            whole = true;
        }
    }
    CHECK(whole);
    return true;
}

static bool preamble_mappings(const litryn_content_realization *result, const char *source)
{
    if (strlen(source) < 3 || memcmp(source, "\xef\xbb\xbf", 3) != 0)
        return true;
    litryn_text_itemization_view v;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(result), &v) == LITRYN_OK);
    for (size_t i = 0; i < v.mapping_count; ++i)
        if (litryn_text_mapping_get(&v, i).owner.domain != LITRYN_FLOW_GENERATED)
            CHECK(litryn_text_mapping_get(&v, i).origin.start >= 3);
    if (strcmp(source + 3, "Text.") == 0)
        CHECK(v.mapping_count == 1 && litryn_text_mapping_get(&v, 0).origin.start == 3 &&
              litryn_text_mapping_get(&v, 0).origin.length == 5);
    return true;
}
#endif
