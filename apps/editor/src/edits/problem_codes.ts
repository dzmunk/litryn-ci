// The codes of the problems a Problems row, a page mark or a Source mark treats apart (the quick
// fixes and notes of edits/problem_fixes.ts), apart from that module, which loads only once a
// source has a problem (edits/problem_help.ts).
/** A call to no command (2000 + LITRYN_SEMANTIC_UNKNOWN_COMMAND). */
export const UNKNOWN_COMMAND = 2005;
/** An option the command does not take (3000 + LITRYN_PUBLISHING_HINT_OPTION_UNKNOWN). */
export const UNKNOWN_OPTION = 3018;
/** A `\\ref` asking for the number of a target with none (2000 +
 * LITRYN_SEMANTIC_UNNUMBERED_TARGET). */
export const UNNUMBERED_TARGET = 2006;
/** A `\\ref(show: title)` to a target with none (2000 + LITRYN_SEMANTIC_UNTITLED_TARGET). */
export const UNTITLED_TARGET = 2007;
/** An inline format with nothing in its braces, `\\emph{}` (4000 +
 * LITRYN_PUBLISHING_WARNING_EMPTY_BODY): the warning stands at the whole command. */
export const EMPTY_BODY = 4600;
/** An object of a page's own standing wholly off it, past its bleed and slug (4000 +
 * LITRYN_PUBLISHING_WARNING_OFF_PAGE): the warning stands at the whole object. */
export const OFF_PAGE = 4005;

/** A name maths has not (3000 + LITRYN_PUBLISHING_HINT_MATH_NAME). */
export const MATH_NAME = 3150;
/** A call in a value to no command (3000 + LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN). */
export const UNKNOWN_COMMAND_VALUE = 3036;
/** A name in arithmetic no `\\let` declares (3000 + LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN). */
export const UNKNOWN_VALUE = 3029;
/** A style no `\\style` declares (3000 + LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN). */
export const UNKNOWN_STYLE = 3170;
/** A value of a kind its option refuses (3000 + LITRYN_PUBLISHING_HINT_VALUE_KIND): at a paint
 * option's bare name, one naming no paint. */
export const VALUE_KIND = 3035;
/** An em or percentage with nothing to resolve it against (3000 +
 * LITRYN_PUBLISHING_HINT_VALUE_CONTEXT). */
export const VALUE_CONTEXT = 3034;
