import { defaultKeymap, indentWithTab } from '@codemirror/commands';
import {
    bracketMatching,
    defaultHighlightStyle,
    StreamLanguage,
    syntaxHighlighting,
} from '@codemirror/language';
import { search, searchKeymap } from '@codemirror/search';
import {
    Annotation,
    ChangeSet,
    EditorState,
    Prec,
    StateEffect,
    StateField,
    Transaction,
} from '@codemirror/state';
import {
    Decoration,
    drawSelection,
    EditorView,
    highlightActiveLine,
    highlightActiveLineGutter,
    keymap,
    lineNumbers,
    showTooltip,
} from '@codemirror/view';
import { $, encoder } from './dom';
import type { EditorPorts } from './editor_ports';
import type { Problem, SourceChange } from './protocol';
import { sourceSearchPanel } from './search_panel';
import {
    type CommandSchema,
    retainedSelection,
    type Completion,
    completeAt,
    emptySchema,
    parseCommandSchema,
} from './source_completion';

// Owns view, sourceComposition, compositionDraft, compositionStart, sourceCompositionDispose.
// Foreign access is restricted to these explicit application ports.
export function createSourceEditor(
    ports: Pick<
        EditorPorts,
        | 'pendingBytes'
        | 'pending'
        | 'message'
        | 'sourceBoundary'
        | 'activePane'
        | 'interruptContinuation'
        | 'refreshFormats'
        | 'queueSource'
        | 'command'
        | 'current'
        | 'busy'
        | 'retire'
        | 'status'
        | 'pump'
        | 'queryCommandSchema'
    >,
): Pick<
    EditorPorts,
    | 'problemUpdate'
    | 'problemNames'
    | 'problemName'
    | 'sourceProblems'
    | 'remote'
    | 'view'
    | 'sourceComposition'
    | 'compositionDraft'
    | 'compositionStart'
    | 'sourceCompositionDispose'
    | 'sourcePosition'
    | 'sourceChanges'
    | 'litrynSyntax'
    | 'makeState'
    | 'installSourceComposition'
> {
    // Build audit enables CodeMirror's existing EditContext manager when explicitly
    // requested. Firefox remains on its independent contenteditable source adapter.
    (
        EditorView as typeof EditorView & {
            EDIT_CONTEXT: boolean;
        }
    ).EDIT_CONTEXT = true;
    const problemUpdate = StateEffect.define<Problem[]>();
    const problemNames: Record<number, string> = {
        1: 'Missing syntax',
        2: 'Unexpected syntax',
        3: 'Invalid aggregate',
        4: 'Invalid string escape',
        5: 'Invalid string byte',
        9: 'Nesting limit',
        12: 'Invalid prose escape',
        13: 'Missing quantity operand',
        14: 'Invalid Lua header',
        15: 'Invalid Lua string',
        16: 'This command takes no body: an empty {} after it only ends its name',
        17: 'Unterminated literal',
        19: 'A space is thin, hair, em, en or figure',
        20: 'Empty parentheses: write the command without them, or end it with {}',
        21: 'An option value is not text in braces: a command takes one body, and [[…]] writes literal text',
        22: "Braces open no command's body here: \\{ and \\} write braces, and a command takes the text it formats as its body",
        23: 'A + or - between two values needs a space on each side, as in a - 5mm; a sign is written against its number, as in -5mm',
        // LITRYN_PUBLISHING_HINT_PROBLEM_BASE + hint; the same text litryn compile reports.
        3001: 'A library path is relative, inside the project, with no `..` or backslash, and ends in .litryn',
        3002: 'This library file is missing: supply it from the project or Dependencies',
        3003: "This library's bytes differ from the sha256 pinned here",
        3004: 'This library file is refused: Dependencies locates the problem in its source',
        3005: 'Text at the document root has no owner: put it in \\paginate{...}',
        3006: 'A Content group at the document root has no owner: put it in \\paginate{...}',
        3007: 'This command has no receiver at the document root and did not run: put it in \\paginate{...}',
        3008: 'A document has at most one root \\lua setup: merge this chunk into the first',
        3009: 'A placed object or group belongs in an ordered body: put it in \\page(...){...}, or repeat it with decorations:',
        3010: 'A page tree body holds \\frame, \\image, \\rectangle, \\ellipse, \\line, \\path, \\union, \\intersect, \\subtract, \\group{...}, declared outlines and uses of declared artworks, \\name(x: ..., y: ...){text}',
        3011: 'Groups nest at most 16 levels',
        3012: 'A \\frame in an \\artwork holds its own text, \\frame(x: ..., y: ..., width: ..., height: ...){text}: a story can be read in one place only',
        3013: 'An image takes x and y, and width or height to scale it, not both: fit it to a box with \\group(width:, height:, fit:){…}',
        3014: 'A rectangle or an ellipse takes x, y, width and height, or area:; a line takes x, y and to: (x: ..., y: ...)',
        3015: "A geometry value is \\rectangle or \\ellipse with width and height, \\path with segments, or \\union, \\intersect or \\subtract of at least two outlines; a declared outline is named bare, clip: lens, and written as a command only in a boolean's body",
        3016: 'A geometry value is an outline and paints nothing: fill, stroke and layer belong where it is drawn, \\lens(x: ..., y: ..., fill: ...)',
        3017: 'This outline is past its bounds: 4,096 segments, plus or minus 4096in, and for a boolean 16 operands and depth 8',
        3018: 'This declaration has no field with this name',
        3019: 'An artwork used inside an \\artwork paints shapes and images only; an artwork with a text frame is placed on a page or as a decoration',
        3020: 'An image names its file first, a String: \\image("images/photo.png", ...)',
        3021: "An image's file is a relative path inside the project, with no `..` or backslash, ending in .png, .jpg, .jpeg, .tif, .tiff, .pdf or .svg",
        3022: 'This image file is missing: supply it from the project or Dependencies',
        3023: "This image file's bytes differ from the sha256 pinned here",
        3024: 'A font names its family first, a String, with weight: 400 or 700 and italic: true or false, and each face of a family once',
        3025: 'A font path is relative, inside the project, with no `..` or backslash, and ends in .ttf or .otf',
        3026: 'This font file is missing: supply it from the project or Dependencies',
        3027: "This font's bytes differ from the sha256 pinned here",
        3028: 'This file is not a usable font: a static OpenType face with outlines',
        3029: 'This name is not a shared value: declare it with \\let(name: ...), or \\use the library that does',
        3030: 'This shared value reaches itself through the values it reads',
        3031: 'A shared value is a quantity expression (numbers with units, and other shared values), a colour, a line, a string of at most 255 bytes, a record or a list',
        3032: 'These values have no result in arithmetic: adding a Length to a Scalar, for example, or dividing by zero',
        3033: 'This expression over shared values leaves the exact number range',
        3034: 'This value holds em or %, and this field has no font size or measure to resolve them against: use an absolute Length',
        3035: 'This field does not admit a value of this kind or sign',
        3036: 'No \\command declares this name: a value in a field calls a value: command',
        3037: 'This command does not give a value this field takes: a field calls a value: command, or a Lua one whose result is the number, length, percentage or angle its returns: declares',
        3038: "This call does not match the command's signature",
        3039: 'Calls nest more than 8 deep in these arguments',
        3040: '\\lua{...} holds helper functions at the file root only: compute a value with \\command(name, ...){...} and call it',
        3041: 'A style needs a name, `for:` or both: \\style(body, ...) or \\style(for: \\heading, ...)',
        3042: '`for:` selects \\heading, \\list, \\caption, \\link, \\verb, \\verbatim, \\contents, \\quote, \\figure, \\equation, \\footnote, \\endnote, \\table, \\row, \\frame, a drawn shape, \\group or \\image',
        3043: "`for:` takes only the options that identify an element: a heading's level, a list's kind and level",
        3044: 'A level is a whole number from 1 to 6',
        3045: 'Decorations are a list, or a record of first: and rest: on a paginate and rest: on a page; left: and right: need a binding',
        3046: 'A story runs through the frames it names: \\story(id, through: [frame, ...]){...}',
        3047: 'Each frame has one text owner: its own text, \\frame(...){text}, or the through: list of one story',
        3048: 'An artwork or an outline is used by writing its name as a command, so it cannot take the name of a built-in command',
        3049: 'An artwork input is a length, a colour or a paint with its default value, inputs: (size: 1in, tone: sand), or a required colour or paint, tone: color, named like no option of a use (x, y, anchor, layer, style, alt, rotation); an artwork reads no input of another kind yet',
        3050: "An artwork input is written as the whole value it gives: a length as the x, y, width or height of a frame, shape or image of that artwork or a coordinate of a line's to:, a colour or paint as a shape's fill: or the paint of its stroke:",
        3051: 'Name a paper with size: (a3, a4, a5, a6, b5, letter, legal or tabloid), or give width and height, not both',
        3052: "A margin, bleed, slug or a paragraph box's inset is a length, or a record of top, right, bottom and left: margin: (top: 1in); inside and outside need a binding",
        3053: "A box of the page, area: page, bleed or margins, sizes a frame, rectangle, ellipse or top-level group with no x, y, width or height of its own, in a page or a decoration's artwork; a group's box is one for every page it decorates and may not depend on the page's side",
        3054: 'A document layer is named by layer: on a top-level child of a page or artwork, one of \\document(layers: [...]), the children in the declared order; layers need default-layer:, and non-printing: lists declared layers, each once',
        3055: 'A spread holds two or more pages, in a row, a column or free with x and y on each page, and paints its other children across them',
        3056: 'Page numbering is arabic, roman, upper-roman, alpha, upper-alpha, symbols or none, or a format with text only before the number, "A-{n}" or "{n:i}"; start: is a whole number from 1',
        3057: 'Numbering is arabic, roman, upper-roman, alpha, upper-alpha, symbols or none, or a format such as "Chapter {n}", "{1}.{n}" or "{p}{n}."',
        3058: "A figure's style sets its numbering: only; style its caption with \\style(for: \\caption, ...)",
        3059: 'A colour is (r:, g:, b:) of whole numbers 0 to 255, (c:, m:, y:, k:) or (gray: 40%) of shares 0% to 100%, (l:, a:, b:) with l 0 to 100 and a and b -128 to 127, shares and Lab in whole hundredths, (spot: "Name", fallback: (c:, m:, y:, k:)), each spot name with one fallback, black, white, paper, registration, a colour named with \\let, or \\tint(colour, amount: 40%)',
        3060: 'This value is a colour or a gradient, read here where a number or length belongs',
        3061: "A gradient is \\linear-gradient([colours], angle: 90deg) or \\radial-gradient([colours]), two to eight colours evenly spaced or (at: 30%, color: sand) records in order; it paints a shape's fill or a whole stroke, not a box's edge, a named line or text",
        3062: "A group's box is width and height together; fit (contain, cover or stretch) and clip: bounds need it, and content-align (top-left ... center ... bottom-right) needs fit or arrange",
        3063: 'A fitted or arranged group needs children with exact bounds (and, to fit, an area): frames, graphics, images and groups, not uses of an artwork, area: leaves or geometry from an input',
        3064: "This image's file is not a PNG, JPEG, TIFF, PDF or SVG whose header gives its size: a PNG's signature, IHDR first with both sides from 1 to 2147483647 and a pHYs, if any, of 9 bytes before the image data; a JPEG's SOI, a frame of 1, 3 or 4 components before its first scan, and a JFIF density, if any, above zero; a TIFF's II or MM and a first directory whose tags read; a PDF's %PDF- at its first byte; an SVG's markup",
        3065: 'A story runs through frames on printing layers or through frames on non-printing ones, not both',
        3066: "A path's body holds only segments: \\move(x: ..., y: ...) starts an outline, \\to(x: ..., y: ...) draws to a point, straight or curved through via: (x: ..., y: ...), and \\close closes it; a \\move is followed by a \\to, and segments belong only in a \\path",
        3067: "A line is a paint, a line's name, or a record of the parts its option takes: paint, width (a positive length), dash: [3pt, 2pt] (one to eight positive lengths; [] is solid), cap: butt, round or square, join: miter, round or bevel, align: inside, center or outside (not on a \\line), and start and end: none, arrow, triangle, circle or bar (on a \\line or a \\path)",
        3068: 'A stroke aligns inside or outside an outline whose every part is closed, and outside a \\path only when it is filled, since an unfilled path may cross itself',
        3069: "Start and end draw arrowheads on a \\line, and on a \\path's open ends: its first outline's start and its last outline's end",
        3070: "A corner is one length of zero or more, or a record of the corners' radii: (top-left: ..., top-right: ..., bottom-right: ..., bottom-left: ...), each at most once; it rounds a \\rectangle, a \\frame or a paragraph box",
        3071: "A box's stroke is one line, or a record of its edges, (top: ..., right: ..., bottom: ..., left: ...), each edge a line and written at most once, with no part of a line beside them",
        3072: 'Box-width is column, text or a length: box-width: 30mm',
        3073: "Overprint is none, fill, stroke or both, and a \\line's is none or stroke",
        3074: 'A CMYK profile is a relative path inside the project, with no `..` or backslash, ending in .icc or .icm: \\document(cmyk-profile: "press.icc")',
        3075: 'This CMYK profile is missing: supply it from the project or Dependencies',
        3076: "This file is not a CMYK ICC profile: an ICC header whose size is the file's, with the signature acsp and the colour space CMYK",
        3077: 'This page reference has not settled after four passes: set with the page it names, the text moves its target to another page',
        3078: 'Tab stops are a list of increasing positive lengths from the line\'s start, at most twelve, each alone or a record, (at: 60mm, align: end), with at: end last and any leader one to eight bytes of text on one line: tab-stops: [30mm, (at: end, align: end, leader: ". ")]',
        3079: 'A drop cap is a number of lines from 1 to 10 and its letters a number from 1 to 8: drop-cap: 3, drop-cap-letters: 1',
        3080: 'An indent is an absolute length: start-indent and end-indent zero or more, first-indent negative for a hanging first line: first-indent: 12pt',
        3081: 'A split paragraph has from 2 to 16 lanes and a gutter between them of a nonnegative length or em: split: 2, split-gutter: 1em',
        3082: "A split paragraph is set in frames whose columns are all one width, wide enough for its lanes and gutters: give the thread's frames equal columns, or fewer lanes",
        3083: 'A split paragraph has no drop cap and is in no list item or table cell: split the paragraph without them',
        3084: "A span is all of its frame's columns or a number of them from 2 to 16: span: all, span: 2",
        3085: "A spanning paragraph is set in frames that all have as many columns of one width, one gutter apart: give the thread's frames equal columns",
        3086: 'A spanning paragraph has no drop cap, is not split and is in no list item, and a table spans whole: span the paragraph without them, or the table, \\table(span: all)',
        3087: "A first line's style sets its text's font-family, font-size, font-weight, italic, color, OpenType features or tracking, and no language, underline, overline, strike, overprint or text-stroke: \\style(opening, caps: small)",
        3088: 'The baseline grid is a positive length, its start a length from zero down the frame, and baseline-grid-align true or false: baseline-grid: 12pt, baseline-grid-align: true',
        3089: "A table's header rows, and its footer rows with them, repeat in every column the table continues in and leave room there for a row: repeat fewer rows (header-rows, footer-rows), or give the column more height",
        3090: "A footnote is set at the foot of a column of a story's frames, and its text has no drop cap, break, table, lanes or span: set the footnote in such text without them, or write \\endnote",
        3091: "This text fits at the top of no column, however many pages are added: its keeps (orphans, widows, keep-with-next, a drop cap's lines, an object at a column's top or bottom with the line after it) or the first lines of its footnotes need more room than a column gives; lower them, shorten the notes or the object, or give the columns more height",
        3092: 'This JPEG is coded in a way that is not read: baseline and progressive Huffman coding at 8 bits with 1, 3 or 4 components are, four with an Adobe marker; save it again as such (arithmetic, lossless, hierarchical and 12-bit JPEG are not)',
        3093: "This image's embedded colour profile cannot be used: it is damaged or incomplete, is not for the image's colours (a grey profile for grey, RGB for colour, CMYK for CMYK), or is a kind PDF does not carry (a device link, an abstract or named-colour profile, a version after 4); save it again with a working profile, or none",
        3095: "A group's blend is one of normal, multiply, screen, overlay, darken, lighten, color-dodge, color-burn, hard-light, soft-light, difference, exclusion, hue, saturation, color and luminosity",
        3096: "An object at its column's top or bottom is set in plain columns: not yet in text with footnotes, a table's header or footer rows, split or spanning paragraphs or the baseline grid, nor in columns that balance; anchor it above, or set it in such text",
        3097: 'This PDF does not read: its header, cross-reference table or stream, trailer, page tree or an object it names is damaged or missing, and no repair is attempted: save it again from the program that made it',
        3098: 'This PDF is encrypted (a password or permissions): save it again without encryption',
        3099: "This PDF compresses its cross-references, an object stream or one of several content streams by a filter other than Flate, or a predictor other than PNG's: save it again with Flate compression",
        3100: 'This PDF page has annotations (links, comments, form fields), which a placed page does not show: flatten or remove them and save it again',
        3101: 'This PDF page uses optional content (layers), which a placed page does not choose between: flatten the layers and save it again',
        3102: 'This PDF page uses a font that is not embedded, and a placed PDF must embed its fonts: save it again with every font embedded',
        3103: 'This PDF has fewer pages than pdf-page asks for',
        3104: 'This PDF is past what a placed page reads: more memory, nesting or cross-reference sections than an image is given',
        3105: "This PDF page uses what a placed page does not read: a version after 1.7, a user unit other than 1, a rotation not a multiple of 90 degrees, a stream in another file, a box with more than nine decimals, or resources that reach the document's pages",
        3106: 'An image whose file is a PDF takes pdf-page, a page number from 1, and pdf-box, one of crop, art, trim, bleed or media: \\image("leaflet.pdf", pdf-page: 2, pdf-box: trim)',
        3107: "A margin note stands in its page's margin one gutter from the text, its top at its anchor line and below the notes before it there, and within the page above its bottom margin: make it smaller, move its anchor up, or anchor it above",
        3108: "This SVG does not read: its XML, a value, a reference inside it, or its root (an svg element in SVG's namespace); a DTD is not read, and the only encoding is UTF-8",
        3109: 'This SVG has a script or an event attribute (onclick, onload, ...), which a placed SVG never runs: save it without them',
        3110: 'This SVG refers to something outside itself (an href or url() not starting with #): a placed SVG reads only its own file',
        3111: 'This SVG embeds an image or foreign content (image, foreignObject), which a placed SVG does not draw: place the image itself, or convert the content to shapes',
        3112: 'This SVG uses a filter or a mask, which a placed SVG does not draw: flatten the effect and save it again',
        3113: 'This SVG uses a style sheet (a style element, an xml-stylesheet, or CSS beyond declarations in a style attribute): save it with presentation attributes',
        3114: 'This SVG is animated, which a placed SVG does not show: save one frame',
        3115: 'This SVG has text, which a placed SVG does not set: convert the text to outlines',
        3116: "This SVG uses what a placed SVG does not draw: use, symbol, marker, pattern, switch, a link, a nested svg, visibility, paint order, vector effects, a dash offset, a gradient's spread, focal point, stop opacity or stroke, more than eight stops, a clip of more than one shape, a percentage or font-relative length, or an attribute it does not know",
        3117: 'This SVG gives no size: write its width and height in absolute units (px, pt, pc, in, cm, mm), or a viewBox',
        3118: 'This SVG is past what a placed SVG reads: more elements, nesting, scopes, items or memory than an image is given, or coordinates past a million units',
        3119: 'A wrap is wrap: none, bounds, outline, jump or jump-column, its wrap-gap a length or a record of top, right, bottom and left, none below zero, and its wrap-side largest, left or right (towards-spine or away-from-spine with a binding); wrap-gap and wrap-side go with wrap',
        3120: "A wrap stands on an object of a page's tree or an artwork's: a rectangle, an ellipse, a line, a path, a drawn outline, an image, a group or an artwork's use, or a decoration",
        3121: "A wrap geometry is not set yet: wrap the object's bounds, its outline, jump or jump-column",
        3122: "Text beside a wrap, in a shaped frame or on a path is set in plain paragraphs: not yet with a table, split or spanning paragraphs or the baseline grid, nor in a shaped frame or on a path with a list, balanced columns, a drop cap, a first line's style or footnotes, nor on a path with a strike, underline, overline, link or paragraph box; move the object, set wrap: none, wrap-ignore: true on the frame, or move the text to a rectangular frame",
        3123: '\\include names one project file at the file root, \\include("chapters/one.litryn"): a relative path ending in .litryn, with no other option and no body',
        3124: 'This file is already included: a document includes each file once',
        3125: "\\document belongs to the main file: an included file takes the document's settings from it",
        3126: 'This file is already in this chain of includes: a file never includes itself, nor a file that includes it',
        3128: 'A shadow is a paint or a record of paint, offset (x:, y:), blur and opacity, as shadow: (paint: black, offset: (x: 1mm, y: 1mm), blur: 1mm, opacity: 75%); a glow the same without offset; each part once, opacity 0% to 100%',
        3129: "A shadow's or a glow's paint is a colour (RGB, grey, CMYK, Lab or a spot colour), or a gradient spanning its pixels when it is blurred: a hard one (blur 0) has no pixels, so its paint is a colour",
        3130: "A shadow's or a glow's blur is a length, 0 for a hard edge, and a feather a positive length",
        3131: "A shadow, a glow or a feather is drawn from filled and stroked shapes and lines, from images (a PNG or TIFF that can be transparent by its alpha, not with blur 0), from frames' text with the figures and objects in it, and from groups of them: not yet from a use of an artwork in the group itself, a mask, a group with its own shadow, glow or feather, a placed PDF page or SVG, or text with a text-stroke",
        3132: "A shadow, a glow or a feather is drawn in page space for each place its group paints: this place has no map to the page (it flattens the group, or is text set in a mask's body)",
        3133: "This shadow, glow or feather needs more pixels than an effect may have (4 million, 65536 on a side) or than its page's effects may have together (16 million), or more outline than one may take (2^20 edges): make it or its blur smaller",
        3134: "A shaped frame takes shape: as a geometry call or a declared outline's name, with x and y and no width, height, area, corner, column-balance or stroke by edge, in a page's tree or its groups: shape: \\ellipse(width: 3in, height: 2in)",
        3135: "Text on a path takes along: as one open or closed path, a geometry call or a declared outline's name, with x and y and none of width, height, inset, gutter, columns, area, corner, column-balance, vertical-align, first-baseline or shape, in a page's tree or its groups; path-side: top or bottom, path-align: baseline, center, ascender or descender, path-effect: rainbow, skew, ribbon, stair or gravity, path-start before path-end within its length",
        3150: "Maths has no name like this: write maths in TeX's notation (\\frac, \\sqrt, \\alpha, \\sum, \\text{...}, ...); Litryn commands do not apply inside",
        3151: 'This maths is malformed here: an argument, a brace, \\left and \\right, or \\begin and \\end do not match, or an atom has two superscripts or subscripts',
        3152: "& and \\\\ align and break the lines of an \\equation, at its top level, or a matrix's cells: inline maths holds one line",
        3153: 'This maths cannot be set: its face has no OpenType MATH table or no glyph for this character, or this build has no maths provider',
        3154: 'Math-font names a family of a declared \\font with an OpenType MATH table (STIX Two Math, Latin Modern Math, ...): this one is not declared or its face has no MATH table',
        3155: "A turned table cell holds no list: its marker hangs beside its item's first line, which turned text does not place yet; write the list in an upright cell. A cell turned 90deg or 270deg holds no footnote's mark and fits its lines across its column. It stands in no table spanning columns, and in no text with an object at a column's top or bottom",
        3156: 'A book holds at most 256 files, each at most 16 includes below the main file',
        3157: "The book's main file no longer includes this file: open the book to edit it, or open this file by itself",
        3158: "Wrap: outline follows a drawn shape's outline, a PNG's or JPEG's picture (a PNG's by its alpha), or a group's of these, in a page's tree: not yet a PDF's or SVG's drawing, a line's, a use's or a decoration's, under a clip or a mask, or inside an artwork; wrap its bounds there",
        3159: "A wrap reaches into the footnotes at its column's foot, which take no wrap: move the object up clear of them, or set wrap: none or wrap-ignore: true on the frame",
        3160: "An object at a column's top or bottom moves that column's lines, and here it would move lines a wrap meets, or move lines into a wrap: the lines are set where they are written; move the object or the wrap to another column, or set wrap: none",
        3161: "A list beside a wrap is not set yet: its marker is not yet placed in the stretch the wrap leaves its item's first line; move the object, set wrap: none or wrap-ignore: true on the frame, or write the items as paragraphs",
        3162: "A drop cap beside a wrap is not set yet: the cap stands at the column's edge beside its paragraph's first lines, which the wrap may narrow from that side, move down past it or set in a later stretch; move the object, set wrap: none or wrap-ignore: true on the frame, or remove the drop cap",
        3163: "A first line's style beside a wrap is not set yet: the styled first line is not composed at the narrower stretch the wrap leaves it; move the object, set wrap: none or wrap-ignore: true on the frame, or remove the first-line style",
        3164: 'Columns that balance beside a wrap are not set yet: balancing tries column heights whose lines the wrap would narrow differently at each trial; move the object, set wrap: none or wrap-ignore: true on the frame, or set column-balance: false',
        3165: "Vertical-align is top, center, bottom or justify; other than top it moves a rectangular frame's composed lines down, which here would move them off what set them: not in a shaped frame, beside a wrap, on the baseline grid, with an object at a column's top or bottom or a spanning paragraph, nor justify with a table, split paragraphs or a drop cap; set vertical-align: top, wrap-ignore: true, or move that text to another frame",
        3166: "First-baseline is ascent, cap-height, x-height, leading or a length of zero or more, how far below the top inset a column's first baseline stands; other than ascent it places a rectangular frame's first lines as they are composed: not in a shaped frame, beside a wrap, nor with an object at a column's top or bottom; set first-baseline: ascent, wrap-ignore: true, or move that text to another frame",
        3167: 'A style sets properties only: an identifying option (level, kind) is written on the element or in for:, and an element-only one (id, x, y, width, height, start, style, ...) on the element; build on another style with base:',
        3168: '\\let, \\style, \\artwork, \\command and \\use share one namespace: another declaration already has this name; rename one of them',
        3169: 'Two for: styles, neither built on the other, set this property on this object: remove it from one, build one on the other with base:, or set it on the object or its own style',
        3170: 'No style has this name: declare it with \\style(name, ...) or name a declared one',
        3171: 'Reset-at is \\heading(level: 1 to 6) or none; reset-at: page waits for numbering by the page a mark is set on',
        3172: 'A marker is a string of 1 to 15 bytes, such as "-" or "*", and a marker gap an absolute length of zero or more',
        3173: 'A name.field reads a field of a record a \\let declares: this record has no such field, or this value is no record',
        3174: 'A shared value and a \\use library may not share a name: rename one',
        3186: "Clip: outline clips a group to its children's combined outline: it needs children with an area (shapes, images, frames and groups of them; a line has none), not uses of an artwork or text nor a group clipped itself, within the shape limits",
        3185: 'Arrange is row, column or grid; a grid takes columns: or rows:, one of them, a whole number from 1; gap: (a length) needs arrange',
        3195: 'This library names a spot ink an earlier library names with another fallback: each spot name has one fallback',
        3196: 'This artwork has an input with no default, which each use gives: \\name(tone: rust), and a decoration as a call, [\\name(tone: rust)]',
        3197: "Lua computes this call's value before layout: its arguments are numbers, lengths, angles, strings, booleans or choices, written out or naming values no Lua computes, with no em or percent",
        3198: 'This value comes from Lua, which runs once the document is trusted',
        3199: "This command's Lua stopped with an error or a limit before giving its value",
        3200: "A library's own value cannot come from Lua: the document using it may call this command in an option",
        3175: 'Break-before: left and right need a binding, so that pages have sides: give \\document a binding, or break before a page',
        3176: "An omitted height fits a rectangular frame to its text, growing from y down (grow: down) or, with grow: up, from y as its bottom edge up: grow is down or up, not with shape, along or area nor with a height written; only the last frame of a story's route, or a frame holding its own text, grows; a growing frame has one column, no column-balance and a width written, and is not in an artwork; a text wrap reaching it or an object at its column's bottom is refused there",
        3215: "This image's file ends before its picture does, as a copy or download cut short leaves it: supply the whole file again, or open it in an image program and save it again",
        3216: "This image's data is damaged: a PNG chunk's checksum or compressed data, a JPEG's coded data or markers, a TIFF's strips or tiles, or bytes after a PNG's end do not read: save it again from the program that made it",
        3217: 'Decoding this image needs more memory than this computer could give it: close other work, or save a copy with fewer pixels',
        3218: "This PNG's gamma or chromaticities (gAMA, cHRM) make no colours: a gamma of zero, or primaries or a white point that do not span colours; save it again with an sRGB chunk or a colour profile",
        3219: 'This PNG is animated (APNG), and an image shows one picture: save the frame you want as a still PNG',
        3220: 'This PNG gives its colours as coding-independent code points (cICP), as HDR and wide-gamut PNGs do, which are not applied: save it again as sRGB without cICP',
        3221: 'This TIFF holds JPEG-compressed data, which is not read: save it again as a TIFF with LZW, ZIP (Deflate) or no compression, or as a JPEG file',
        3222: "This TIFF's compression is not read (CCITT fax, LZMA, Zstandard, WebP or an old LZW): save it again with LZW, ZIP (Deflate), PackBits or no compression",
        3223: "This TIFF's form is not read: a TIFF image is greyscale, RGB or CMYK at 8 or 16 bits a channel, with or without alpha, not a palette, bilevel, floating-point, YCbCr or Lab image or a BigTIFF: save it again in such a form, or as a PNG",
        // PDF/X-4 export's refusals (LIVE_PUBLISHING "PDF/X-4"), from the export dialog.
        3225: 'PDF/X-4 needs the press\'s CMYK profile as its output intent: name it with \\document(cmyk-profile: "press.icc") (Export, Choose CMYK profile)',
        3226: "PDF/X-4's output intent is a printer's profile: this CMYK profile is not an output profile (class prtr) of ICC version 2 or 4.0 to 4.4; use the print shop's press profile",
        3227: 'PDF/X-4 needs a title: write \\document(title: "...")',
        3228: "PDF/X-4's metadata cannot carry a control character in the document's title, author, description or keywords: remove the \\u{...} that writes it",
        3229: 'This placed PDF page paints in device RGB, which PDF/X-4 does not take: export it as PDF/X-4 (or with its RGB tagged with a profile, or a DefaultRGB profile in each of its resources) and place that',
        3230: 'This placed PDF page holds what PDF/X-4 forbids (an interpolated image, a transfer function or an ICC profile later than version 4.4): export it as PDF/X-4 and place that',
        3231: "This placed PDF page's content is in a form the PDF/X-4 check does not read (a filter other than Flate): export it as PDF/X-4 and place that",
        3232: 'PDF/X-4 takes pages up to 14,400 points (200 inches) on a side, bleed and slug included, and this page is larger: make it smaller, or export an ordinary PDF',
        3233: "This image's own ICC profile is a version PDF/X-4 does not take (it takes 2, and 4.0 to 4.4): convert the image to such a profile, or to sRGB, and place that",
        // LITRYN_PUBLISHING_WARNING_BASE + kind: warnings, which never block output.
        4001: 'This shape has no fill and no stroke, so it paints nothing: give it fill: or stroke:',
        4002: 'No text uses this style: name it where it applies, or give it for:',
        4003: "This frame reaches past its page's bleed, where output trims it away",
        4004: 'This frame is empty: its story holds no text',
        4005: 'A blank page stands before this spread, so that it starts on a left page',
        4006: "This frame grows with its text past its page's bleed, where output trims it away",
        4015: 'This image prints at fewer than 150 pixels per inch as placed, so it may look soft or blocky in print: place it smaller, or use a file with more pixels',
        4010: 'Needs trust: this value comes from Lua, so the page shows a stand-in until the document is trusted',
        4020: "This ICC profile's version is newer than the 4.2 this export reads PDF/X-4 as citing: it is written all the same, and the print shop's preflight should confirm it is accepted",
    };
    const problemName = (p: Problem) =>
        problemNames[p.code] ||
        (p.code >= 4000
            ? 'Warning'
            : p.code >= 3000
              ? 'Native document graph refusal'
              : p.code === 2004
                ? 'No \\endnotes after this endnote in its text collects it: write \\endnotes where its notes belong'
                : p.code >= 2003
                  ? 'This target is on a non-printing layer: output has nothing there to refer to'
                  : p.code === 2002
                    ? 'List nesting is deeper than eight levels'
                    : p.code === 2001
                      ? 'No heading or figure has this label'
                      : p.code === 2000
                        ? 'This label is already used'
                        : p.code >= 1000
                          ? 'Native page/font/layout refusal'
                          : 'Native syntax refusal');
    const isWarning = (p: Problem) => p.code >= 4000;
    const sourceProblems = StateField.define({
        create: () => Decoration.none,
        update(value, transaction) {
            if (transaction.docChanged) value = Decoration.none;
            for (const effect of transaction.effects)
                if (effect.is(problemUpdate)) {
                    value = Decoration.set(
                        effect.value
                            .filter((p) => p.from <= p.to && p.to <= transaction.state.doc.length)
                            .map((p) =>
                                p.from === p.to
                                    ? Decoration.line({
                                          attributes: {
                                              class: isWarning(p)
                                                  ? 'cm-native-warning-line'
                                                  : 'cm-native-problem-line',
                                              title: problemName(p),
                                          },
                                      }).range(transaction.state.doc.lineAt(p.from).from)
                                    : Decoration.mark({
                                          class: isWarning(p)
                                              ? 'cm-native-warning'
                                              : 'cm-native-problem',
                                          attributes: { title: problemName(p) },
                                      }).range(p.from, p.to),
                            ),
                        true,
                    );
                }
            return value;
        },
        provide: (field) => EditorView.decorations.from(field),
    });
    const remote = Annotation.define<boolean>();
    let view: EditorView;
    let sourceComposition = false;
    let compositionDraft: ChangeSet | null = null;
    let compositionStart: EditorState | null = null;
    let sourceCompositionDispose = () => {};
    function sourcePosition() {
        if (!view) return;
        const pos = view.state.selection.main.head,
            line = view.state.doc.lineAt(pos);
        $('source-position').textContent = `Ln ${line.number}, Col ${pos - line.from + 1}`;
    }
    function sourceChanges(changes: ChangeSet) {
        const items: SourceChange[] = [];
        let bytes = 0;
        changes.iterChanges((from, to, _a, _b, insert) => {
            const text = insert.toString();
            bytes += encoder.encode(text).length;
            items.push({ from, to, text });
        });
        return { items, bytes };
    }
    // Approximate highlighting only; the native parser owns the grammar. A
    // literal group [=*[ ... ]=*] after a command name or inside its options is
    // opaque data until the same-level closer, even across lines.
    type LitrynLine = { level: number; command: boolean; depth: number };
    const litrynSyntax = StreamLanguage.define<LitrynLine>({
        startState: () => ({ level: -1, command: false, depth: 0 }),
        token(stream, state) {
            if (state.level >= 0) {
                const closer = new RegExp(`\\]={${state.level}}\\]`);
                const at = stream.string.slice(stream.pos).search(closer);
                if (at < 0) stream.skipToEnd();
                else {
                    stream.pos += at + state.level + 2;
                    state.level = -1;
                }
                return 'string';
            }
            // A comment opens only where -- begins a line after optional spaces/tabs.
            if (stream.sol() && stream.match(/[ \t]*--/)) {
                stream.skipToEnd();
                return 'comment';
            }
            if (stream.eatSpace()) return null;
            const opener = (state.command || state.depth > 0) && stream.match(/\[(=*)\[/);
            if (opener) {
                state.level = (opener as RegExpMatchArray)[1].length;
                state.command = false;
                return 'string';
            }
            if (
                stream.match(
                    /\\[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)*/,
                )
            ) {
                state.command = true;
                return 'keyword';
            }
            if ((state.command || state.depth > 0) && stream.eat('(')) {
                state.depth++;
                state.command = false;
                return null;
            }
            if (state.depth > 0 && stream.eat(')')) {
                state.command = --state.depth === 0;
                return null;
            }
            state.command = false;
            if (stream.match(/"(?:[^"\\]|\\.)*"/)) return 'string';
            if (stream.match(/\b\d+(?:\.\d+)?(?:pt|in|mm|cm)?\b/)) return 'number';
            stream.next();
            return null;
        },
    });
    // Completion reads only the native schema query, which never executes setup, so it
    // is available before trust. A stale list is harmless: it inserts through the same
    // transaction path as typing and the native parser remains the authority.
    let schema: CommandSchema = emptySchema;
    let schemaIdentity = '';
    let schemaWanted = false;
    type CompletionState = Completion & { selected: number };
    const setCompletion = StateEffect.define<Completion | null>();
    const moveCompletion = StateEffect.define<number>();
    const completionState = StateField.define<CompletionState | null>({
        create: () => null,
        update(value, transaction) {
            if (transaction.docChanged || transaction.selection) value = null;
            for (const effect of transaction.effects) {
                if (effect.is(setCompletion))
                    value = effect.value && {
                        ...effect.value,
                        selected: retainedSelection(value, effect.value),
                    };
                if (effect.is(moveCompletion) && value)
                    value = {
                        ...value,
                        selected:
                            (value.selected + effect.value + value.options.length) %
                            value.options.length,
                    };
            }
            return value;
        },
        provide: (field) =>
            showTooltip.computeN([field], (state) => {
                const value = state.field(field);
                if (!value) return [];
                return [
                    {
                        pos: value.from,
                        above: false,
                        strictSide: false,
                        arrow: false,
                        create: () => {
                            const dom = document.createElement('ul');
                            dom.className = 'source-completion';
                            dom.setAttribute('role', 'listbox');
                            dom.setAttribute('aria-label', 'Declared commands');
                            value.options.forEach((option, i) => {
                                const item = document.createElement('li');
                                item.setAttribute('role', 'option');
                                item.setAttribute('aria-selected', String(i === value.selected));
                                item.title = option.info;
                                const label = document.createElement('b');
                                label.textContent = option.label;
                                const detail = document.createElement('span');
                                detail.textContent = option.detail;
                                item.append(label, detail);
                                item.addEventListener('mousedown', (event) => {
                                    event.preventDefault();
                                    acceptCompletion(i);
                                });
                                dom.append(item);
                            });
                            return { dom };
                        },
                    },
                ];
            }),
    });
    function openCompletion() {
        if (!view || sourceComposition) return false;
        const found = view.state.selection.main.empty
            ? completeAt(view.state.doc.toString(), view.state.selection.main.head, schema)
            : null;
        if (found || view.state.field(completionState))
            view.dispatch({ effects: setCompletion.of(found) });
        return found !== null;
    }
    // The query waits for idle source; while input is pending it retries shortly, and a
    // reply reopens the list only if the caret still has something to offer and the list
    // was not dismissed meanwhile. A list already showing keeps the option the user chose.
    let schemaRetry = 0;
    let schemaReopens = false;
    function refreshSchema() {
        schemaReopens = true;
        const current = ports.current;
        if (
            !current ||
            `${current.document}:${current.revision}:${current.libraryGeneration}` ===
                schemaIdentity
        )
            return;
        schemaWanted = true;
        if (schemaRetry) return;
        schemaRetry = window.setTimeout(() => {
            schemaRetry = 0;
            const asked = ports.current;
            if (!asked) return;
            void ports
                .queryCommandSchema()
                .then((reply) => {
                    if (!reply.commandSchema) throw Error('Source moved on');
                    schema = parseCommandSchema(reply.commandSchema);
                    schemaIdentity = `${asked.document}:${asked.revision}:${asked.libraryGeneration}`;
                    schemaWanted = false;
                    if (schemaReopens && view?.hasFocus) openCompletion();
                })
                .catch(() => {
                    if (schemaWanted) refreshSchema();
                });
        }, 60);
    }
    function acceptCompletion(index?: number) {
        const value = view?.state.field(completionState);
        if (!value) return false;
        const option = value.options[index ?? value.selected];
        view.dispatch({
            changes: { from: value.from, to: value.to, insert: option.insert },
            selection: { anchor: value.from + option.insert.length },
            userEvent: 'input.complete',
            effects: setCompletion.of(null),
        });
        return true;
    }
    const completionKeys = Prec.highest(
        keymap.of([
            {
                key: 'Ctrl-Space',
                run: () => {
                    refreshSchema();
                    return openCompletion();
                },
            },
            {
                key: 'ArrowDown',
                run: () => {
                    if (!view.state.field(completionState)) return false;
                    view.dispatch({ effects: moveCompletion.of(1) });
                    return true;
                },
            },
            {
                key: 'ArrowUp',
                run: () => {
                    if (!view.state.field(completionState)) return false;
                    view.dispatch({ effects: moveCompletion.of(-1) });
                    return true;
                },
            },
            { key: 'Enter', run: () => acceptCompletion() },
            { key: 'Tab', run: () => acceptCompletion() },
            {
                key: 'Escape',
                run: () => {
                    if (!view.state.field(completionState)) return false;
                    schemaReopens = false;
                    view.dispatch({ effects: setCompletion.of(null) });
                    return true;
                },
            },
        ]),
    );
    function makeState(text: string) {
        return EditorState.create({
            doc: text,
            extensions: [
                EditorState.transactionFilter.of((transaction) => {
                    if (!transaction.docChanged || transaction.annotation(remote))
                        return transaction;
                    let bytes = 0;
                    transaction.changes.iterChanges((_a, _b, _c, _d, insert) => {
                        bytes += encoder.encode(insert.toString()).length;
                    });
                    // Only the queue's depth backs input off; its bytes and the source's
                    // length have no ceiling (ROADMAP D11).
                    if (ports.pending.length >= 256) {
                        ports.message(
                            'Source input was not accepted: the pending queue is full. Wait for synchronization or use recovery download.',
                        );
                        return [];
                    }
                    return transaction;
                }),
                sourceProblems,
                completionState,
                completionKeys,
                lineNumbers(),
                highlightActiveLine(),
                highlightActiveLineGutter(),
                drawSelection(),
                bracketMatching(),
                search({ top: true, literal: true, createPanel: sourceSearchPanel }),
                litrynSyntax,
                syntaxHighlighting(defaultHighlightStyle),
                EditorView.contentAttributes.of({
                    'aria-label': 'Litryn source editor',
                    spellcheck: 'false',
                }),
                keymap.of([...defaultKeymap, indentWithTab, ...searchKeymap]),
                EditorView.updateListener.of((update) => {
                    if (update.focusChanged || (update.selectionSet && !update.docChanged))
                        ports.sourceBoundary++;
                    if (update.focusChanged && view?.hasFocus) {
                        ports.activePane = 'source';
                        ports.interruptContinuation(
                            'Source focus interrupted pending visual typing.',
                        );
                    }
                    sourcePosition();
                    if (update.selectionSet || update.focusChanged)
                        queueMicrotask(() => void ports.refreshFormats());
                    for (const transaction of update.transactions) {
                        if (!transaction.docChanged || transaction.annotation(remote)) continue;
                        if (sourceComposition) {
                            compositionDraft = compositionDraft
                                ? compositionDraft.compose(transaction.changes)
                                : transaction.changes;
                        } else if (transaction.isUserEvent('input.type.compose')) {
                            // An unassociated or cancelled widget composition is presentation only.
                            // Revert only this exact still-current transaction, never a newer draft.
                            queueMicrotask(() => {
                                if (view.state === transaction.state)
                                    view.dispatch({
                                        changes: transaction.changes.invert(
                                            transaction.startState.doc,
                                        ),
                                        selection: transaction.startState.selection,
                                        annotations: remote.of(true),
                                    });
                            });
                            ports.message(
                                'Unassociated source composition refused. Source remains unchanged.',
                            );
                        } else {
                            const event = transaction.annotation(Transaction.userEvent) || '';
                            const group = [
                                'input.type',
                                'delete.backward',
                                'delete.forward',
                            ].includes(event)
                                ? `${ports.sourceBoundary}:${event}`
                                : '';
                            ports.queueSource(transaction.changes, group);
                        }
                    }
                    // Typing a command, option or value offers the declared list.
                    if (
                        update.transactions.some((t) => t.isUserEvent('input.type')) &&
                        !sourceComposition
                    ) {
                        const head = update.state.selection.main.head;
                        if (/[\\(,:"]/.test(update.state.sliceDoc(Math.max(0, head - 1), head)))
                            refreshSchema();
                        queueMicrotask(() => {
                            if (view?.hasFocus) openCompletion();
                        });
                    }
                }),
                EditorView.domEventHandlers({
                    beforeinput(event) {
                        if (
                            event.inputType === 'historyUndo' ||
                            event.inputType === 'historyRedo'
                        ) {
                            event.preventDefault();
                            void ports.command(event.inputType === 'historyUndo' ? 'undo' : 'redo');
                            return true;
                        }
                        return false;
                    },
                }),
            ],
        });
    }
    function installSourceComposition() {
        // Source preedit is a pending CodeMirror transaction chain, never a native
        // source command. Terminal protocols are observed independently of the visual
        // sink. No current DOM/EditContext text is read to infer the final payload.
        const listeners = new AbortController();
        sourceCompositionDispose = () => listeners.abort();
        const content = view.contentDOM as HTMLElement & {
            editContext?: EventTarget;
        };
        const surface = content.editContext || content;
        let candidate = '',
            fresh = false,
            terminal = false,
            ended = '',
            token = 0;
        const contextDocument = ports.current?.document;
        const valid = (value: string) =>
            typeof value === 'string' &&
            value.length <= 65536 &&
            value.isWellFormed() &&
            !value.includes('\0') &&
            encoder.encode(value).length <= 65536;
        const associated = () =>
            ports.current?.document === contextDocument &&
            view.contentDOM === content &&
            content.ownerDocument.hasFocus() &&
            content.ownerDocument.activeElement === content;
        const begin = (event: Event) => {
            if (!event.isTrusted || !associated()) return;
            if (sourceComposition) {
                cancel();
                return;
            }
            if (ports.busy || ports.pending.length) {
                ports.message('Wait for the current source acknowledgement before composing.');
                return;
            }
            token++;
            sourceComposition = true;
            compositionStart = view.state;
            compositionDraft = null;
            candidate = '';
            fresh = false;
            terminal = false;
            ended = '';
            ports.retire();
            ports.status();
        };
        const cancel = () => {
            if (!sourceComposition) return;
            token++;
            const start = compositionStart;
            sourceComposition = false;
            compositionDraft = null;
            compositionStart = null;
            if (start)
                view.dispatch({
                    changes: { from: 0, to: view.state.doc.length, insert: start.doc },
                    selection: start.selection,
                    annotations: remote.of(true),
                });
            ports.status();
            void ports.pump();
        };
        const complete = () => {
            if (!sourceComposition || !associated()) {
                cancel();
                return;
            }
            const changes = compositionDraft;
            sourceComposition = false;
            compositionDraft = null;
            compositionStart = null;
            if (changes) ports.queueSource(changes);
            ports.status();
            void ports.pump();
        };
        const scheduleComplete = () => {
            const captured = token;
            queueMicrotask(() => {
                if (captured === token) complete();
            });
        };
        surface.addEventListener('compositionstart', begin, { signal: listeners.signal });
        if (content.editContext) {
            surface.addEventListener(
                'textupdate',
                (event: Event) => {
                    const e = event as Event & {
                        text: string;
                    };
                    if (!sourceComposition || !e.isTrusted) return;
                    if (!valid(e.text)) {
                        cancel();
                        return;
                    }
                    candidate = e.text;
                    fresh = !!candidate;
                    terminal = false;
                },
                { signal: listeners.signal },
            );
            surface.addEventListener(
                'textformatupdate',
                (event: Event) => {
                    const e = event as Event & {
                        getTextFormats: () => unknown[];
                    };
                    if (sourceComposition && e.isTrusted && fresh)
                        terminal = e.getTextFormats().length === 0;
                },
                { signal: listeners.signal },
            );
            surface.addEventListener(
                'compositionend',
                (event: Event) => {
                    const e = event as CompositionEvent;
                    if (!sourceComposition) return;
                    if (
                        e.isTrusted &&
                        fresh &&
                        terminal &&
                        e.data === candidate &&
                        valid(candidate)
                    )
                        scheduleComplete();
                    else cancel();
                },
                { signal: listeners.signal },
            );
        } else {
            surface.addEventListener(
                'compositionend',
                (event: Event) => {
                    const e = event as CompositionEvent;
                    if (!sourceComposition) return;
                    if (e.isTrusted && e.data && valid(e.data)) ended = e.data;
                    else cancel();
                },
                { signal: listeners.signal },
            );
            surface.addEventListener(
                'input',
                (event: Event) => {
                    const e = event as InputEvent;
                    if (
                        sourceComposition &&
                        ended &&
                        e.isTrusted &&
                        !e.isComposing &&
                        e.inputType === 'insertCompositionText' &&
                        e.data === ended
                    )
                        scheduleComplete();
                },
                { signal: listeners.signal },
            );
        }
        content.addEventListener(
            'keydown',
            (event) => {
                if (event.key === 'Escape' && sourceComposition) cancel();
            },
            { signal: listeners.signal },
        );
        content.addEventListener('blur', cancel, { signal: listeners.signal });
        window.addEventListener('pagehide', cancel, { signal: listeners.signal });
        document.addEventListener(
            'pointerdown',
            (event) => {
                if (sourceComposition) {
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    ports.message(
                        'Finish or cancel source composition before changing its selection.',
                    );
                }
            },
            { capture: true, signal: listeners.signal },
        );
    }
    return {
        problemUpdate,
        problemNames,
        problemName,
        sourceProblems,
        remote,
        get view() {
            return view;
        },
        set view(value) {
            view = value;
        },
        get sourceComposition() {
            return sourceComposition;
        },
        set sourceComposition(value) {
            sourceComposition = value;
        },
        get compositionDraft() {
            return compositionDraft;
        },
        set compositionDraft(value) {
            compositionDraft = value;
        },
        get compositionStart() {
            return compositionStart;
        },
        set compositionStart(value) {
            compositionStart = value;
        },
        get sourceCompositionDispose() {
            return sourceCompositionDispose;
        },
        set sourceCompositionDispose(value) {
            sourceCompositionDispose = value;
        },
        sourcePosition,
        sourceChanges,
        litrynSyntax,
        makeState,
        installSourceComposition,
    };
}
