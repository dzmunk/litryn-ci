#ifndef LITRYN_TEST_LUA_CASES_H
#define LITRYN_TEST_LUA_CASES_H

/* Independently authored payloads. The boundary suite checks the exact payload
 * and following Litryn owner. The evaluator independently admits the common
 * language or refuses a dialect-specific specimen; storage never executes it. */
static const char *const lua_valid_payloads[] = {
    "return 55",
    ("local function sum_to(n) local total=0 for i=1,n do total=total+i end return total end "
     "return "
     "sum_to(10)"),
    "local t={left=20,right=22}; return t.left+t.right",
    "return 'Hello'",
    "return '\\a\\b\\f\\n\\r\\t\\v\\\\\\\"\\\'\\000\\255\\x7d\\u{1F600}'",
    "return '\\z \t\r\n\n\r }'",
    "return 'a\\\nb\\\r\nc\\\rd\\\n\re}'",
    "return [=[ } --[[ \\strong{opaque} ]] ]=]",
    "--[[one --[[two]]\n return [==[ ]=] } ]==]",
    "--[=[ \" } \\lua{ --[[ ]=]\nreturn 42",
    "-- comment }\rreturn 42",
    "-- comment }\n\rreturn 42",
    "# header } ' [[ \\lua{\nreturn 42",
    "\xef\xbb\xbf# header }\r\nreturn 42",
    "\xef\xbb\xbfreturn 42",
    "return 0x1.8p1 + 1_000",
    "local x=0 ::again:: x=x+1 if x<2 then goto again end return x",
};

#endif
