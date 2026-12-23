#include "authored_wrapper.h"

bool litryn_authored_wrapper_description(litryn_authored_wrapper_kind kind,
                                         litryn_authored_wrapper_facts *out_facts)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_WRAPPER_STRONG:
            *out_facts =
                (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"\\strong{",
                                                .opening_length = sizeof("\\strong{") - 1,
                                                .syntax_kind = LITRYN_SYNTAX_STRONG};
            return true;
        case LITRYN_AUTHORED_WRAPPER_EMPHASIS:
            *out_facts =
                (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"\\emph{",
                                                .opening_length = sizeof("\\emph{") - 1,
                                                .syntax_kind = LITRYN_SYNTAX_EMPHASIS};
            return true;
        case LITRYN_AUTHORED_WRAPPER_STRIKE:
            *out_facts =
                (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"\\strike{",
                                                .opening_length = sizeof("\\strike{") - 1,
                                                .syntax_kind = LITRYN_SYNTAX_STRIKE};
            return true;
        case LITRYN_AUTHORED_WRAPPER_UNDERLINE:
            *out_facts =
                (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"\\underline{",
                                                .opening_length = sizeof("\\underline{") - 1,
                                                .syntax_kind = LITRYN_SYNTAX_UNDERLINE};
            return true;
        case LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT:
            *out_facts = (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"^{",
                                                         .opening_length = 2,
                                                         .syntax_kind = LITRYN_SYNTAX_SUPERSCRIPT};
            return true;
        case LITRYN_AUTHORED_WRAPPER_SUBSCRIPT:
            *out_facts = (litryn_authored_wrapper_facts){.opening = (const unsigned char *)"_{",
                                                         .opening_length = 2,
                                                         .syntax_kind = LITRYN_SYNTAX_SUBSCRIPT};
            return true;
        default:
            return false;
    }
}

const char *litryn_authored_wrapper_cleared(litryn_authored_wrapper_kind kind)
{
    switch (kind)
    {
        case LITRYN_AUTHORED_WRAPPER_STRONG:
            return "\\format(font-weight: 400){";
        case LITRYN_AUTHORED_WRAPPER_EMPHASIS:
            return "\\format(italic: false){";
        case LITRYN_AUTHORED_WRAPPER_STRIKE:
            return "\\format(strike: false){";
        case LITRYN_AUTHORED_WRAPPER_UNDERLINE:
            return "\\format(underline: false){";
        default:
            return NULL;
    }
}

bool litryn_authored_wrapper_property(litryn_authored_wrapper_kind kind, const char **name,
                                      const char **on, const char **off)
{
    const bool strong = kind == LITRYN_AUTHORED_WRAPPER_STRONG;
    *name = strong                                      ? "font-weight"
            : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS  ? "italic"
            : kind == LITRYN_AUTHORED_WRAPPER_STRIKE    ? "strike"
            : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? "underline"
                                                        : NULL;
    *on = strong ? "700" : "true";
    *off = strong ? "400" : "false";
    return *name != NULL;
}
