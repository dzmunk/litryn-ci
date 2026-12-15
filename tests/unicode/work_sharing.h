#ifndef LITRYN_TEST_WORK_SHARING_H
#define LITRYN_TEST_WORK_SHARING_H
#include "editor_delete.h"
#define LITRYN_TEST_SCAN_DECL(prefix) \
    litryn_result prefix##_select( \
        const litryn_source *, litryn_u64, const litryn_authored_result *, litryn_authored_handle, \
        litryn_authored_delete_domain, size_t, bool, litryn_editor_delete_selection *, \
        litryn_editor_delete_measurement *); \
    litryn_result prefix##_discover( \
        const litryn_source *, litryn_u64, const litryn_authored_result *, litryn_authored_handle, \
        litryn_authored_delete_domain, size_t, bool, litryn_editor_delete_selection *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_survivors( \
        const litryn_source *, litryn_u64, const litryn_authored_result *, litryn_authored_handle, \
        litryn_authored_delete_domain, litryn_editor_delete_selection, \
        litryn_editor_delete_selection *, litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_validate_range( \
        const litryn_source *, litryn_u64, const litryn_authored_result *, litryn_authored_handle, \
        litryn_authored_delete_domain, size_t, size_t, litryn_editor_delete_selection *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_boundary_query( \
        const litryn_source *, litryn_u64, const litryn_authored_profile_projection *, size_t, \
        size_t, size_t, bool, bool, litryn_editor_boundary_outcome *, size_t *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_boundary_validate_range( \
        const litryn_source *, litryn_u64, const litryn_authored_profile_projection *, size_t, \
        size_t, size_t, size_t, bool *, litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_boundary_validate_join( \
        const litryn_source *, litryn_u64, const litryn_authored_profile_projection *, size_t, \
        size_t, const litryn_authored_profile_projection *, size_t, size_t, bool *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_validate_document_seam( \
        const litryn_source *, litryn_u64, const litryn_authored_formatted_text *, size_t, \
        const litryn_authored_formatted_text *, size_t, bool *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_boundary_validate_replacement( \
        const litryn_source *, litryn_u64, const litryn_authored_formatted_text *, size_t, \
        const litryn_authored_formatted_text *, size_t, const void *, size_t, bool *, \
        litryn_editor_delete_pass_measurement *); \
    litryn_result prefix##_validate_text_seam( \
        const unsigned char *, size_t, const unsigned char *, size_t, const unsigned char *, \
        size_t, bool *, size_t *, litryn_editor_delete_pass_measurement *); \
    size_t prefix##_state_bytes(void); \
    extern size_t prefix##_decoded_scalars; \
    extern size_t prefix##_traversed
LITRYN_TEST_SCAN_DECL(litryn_test_observed);
LITRYN_TEST_SCAN_DECL(litryn_test_reference);
LITRYN_TEST_SCAN_DECL(litryn_test_full_pair);
#undef LITRYN_TEST_SCAN_DECL
#endif
