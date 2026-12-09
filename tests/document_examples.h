#ifndef LITRYN_DOCUMENT_EXAMPLES_H
#define LITRYN_DOCUMENT_EXAMPLES_H
static const char document_setup[] =
    "\\command(important, inputs: (prefix: \"Important: \"), takes: blocks){ return "
    "doc.strong({body=doc.content({doc.text(prefix),body})}) }\n"
    "\\command(versus, inputs: (separator: \" versus \"), takes: inline){ return "
    "join(body, separator) }\n"
    "\\command(b, takes: inline){ return doc.strong({body=body}) }\n"
    "\\lua{function join(a, s) return doc.content({a, doc.text(s)}) end}";
static const char document_prose[] =
    "Opening paragraph.\n\nThis is \\important{one sentence}.\n\n"
    "\\important(prefix: \"Note: \" ){First paragraph.\n\nSecond paragraph.}\n\n"
    /* One body; the group after it is the paragraph's own Content (LANGUAGE_12 §12). */
    "\\versus{\\b{A}}{\\important(prefix: \"\"){B}}\n\nClosing paragraph.";

#endif
