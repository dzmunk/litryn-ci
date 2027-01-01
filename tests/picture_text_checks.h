#ifndef LITRYN_PICTURE_TEXT_CHECKS_H
#define LITRYN_PICTURE_TEXT_CHECKS_H

/* Which text describes a picture, read in PDF output. Included by test_pdf_reading.h after
 * document_pairs.h. */

/* An image inside a group in text describes the group's picture as the group's own `alt` does: in
 * a figure, in a line, on lines of its own, cropped or drawn whole, written or made in Lua. The
 * group's own comes first, an empty one too. */
static bool picture_texts_found(void)
{
#define TEXTED_IMAGE(own) "{\\image(\"resources/gradient.png\"" own ")}"
#define TEXTED_CROP "width: 1in, height: 0.5in, fit: cover, clip: bounds"
#define TEXTED_TURN "width: 1in, height: 0.5in, fit: contain, rotation: 10deg"
#define TEXTED_ALT ", alt: \"A ramp\""
#define TEXTED_LINE(options, own) \
    "\\paginate(a){Before \\group(" options ")" TEXTED_IMAGE(own) " after.}\n"
#define TEXTED_ALONE(options, own) \
    "\\paginate(a){Before.\n\n\\group(" options ")" TEXTED_IMAGE(own) "\n\nAfter.}\n"
#define TEXTED_FIGURE(options, own) \
    "\\paginate(a){Before.\n\n\\figure{\\group(" options \
    ")" TEXTED_IMAGE(own) "\\caption{Ramp.}}\n\nAfter.}\n"
#define TEXTED_LUA(group, own) \
    "\\command(made, returns: blocks){ return doc.figure{body = {doc.group{width = 1 * inch, " \
    "height = 0.5 * inch, fit = 'cover', clip = 'bounds'" group \
    ", body = {doc.image{file = 'resources/gradient.png'" own \
    "}}}, doc.caption{body = 'Ramp.'}}} }\n\\paginate(a){Before.\n\n\\made\n\nAfter.}\n"
#define TEXTED_ROWS(name, form, options) \
    {name "-on", form(options, TEXTED_ALT), form(options, ""), false}, \
        {name, form(options, TEXTED_ALT), form(options TEXTED_ALT, ""), true}, \
        {name "-both", form(options TEXTED_ALT, ", alt: \"A line\""), \
         form(options TEXTED_ALT, ""), true}, \
        {name "-empty", form(options, ", alt: \"\""), form(options ", alt: \"\"", ""), true}, \
    { \
        name "-silent", form(options ", alt: \"\"", TEXTED_ALT), form(options ", alt: \"\"", ""), \
            true \
    }
    static const document_pair pairs[] = {
        TEXTED_ROWS("line", TEXTED_LINE, TEXTED_CROP),
        TEXTED_ROWS("line-whole", TEXTED_LINE, TEXTED_TURN),
        TEXTED_ROWS("above", TEXTED_ALONE, TEXTED_CROP ", anchor: above"),
        TEXTED_ROWS("figure", TEXTED_FIGURE, TEXTED_CROP),
        TEXTED_ROWS("figure-whole", TEXTED_FIGURE, TEXTED_TURN),
        {"lua-on", TEXTED_LUA("", ", alt = 'A ramp'"), TEXTED_LUA("", ""), false},
        {"lua", TEXTED_LUA("", ", alt = 'A ramp'"), TEXTED_LUA(", alt = 'A ramp'", ""), true},
        {"lua-written", TEXTED_LUA("", ", alt = 'A ramp'"), TEXTED_FIGURE(TEXTED_CROP, TEXTED_ALT),
         true},
    };

#undef TEXTED_IMAGE
#undef TEXTED_CROP
#undef TEXTED_TURN
#undef TEXTED_ALT
#undef TEXTED_LINE
#undef TEXTED_ALONE
#undef TEXTED_FIGURE
#undef TEXTED_LUA
#undef TEXTED_ROWS
    CHECK(pairs_hold("texted", pairs, sizeof(pairs) / sizeof(pairs[0])));
    puts("PASS an image's alt describes the group in text that holds it, cropped or drawn whole, "
         "unless the group writes its own");
    return true;
}

#endif
