import fieldNotes from '../../../../../examples/field-notes.litryn';
import river from '../../../../../examples/resources/river.png';
import riverBrighter from '../../../../../examples/resources/river-brighter.png';
import decorations from '../../../../../examples/decorations.litryn';
import frameText from '../../../../../examples/frame-text.litryn';
import reusableHeader from '../../../../../examples/reusable-header.litryn';
import pageSettings from '../../../../../examples/page-settings.litryn';
import documentLayers from '../../../../../examples/document-layers.litryn';
import nonPrinting from '../../../../../examples/non-printing.litryn';
import facingPages from '../../../../../examples/facing-pages.litryn';
import spread from '../../../../../examples/spread.litryn';
import masterPages from '../../../../../examples/master-pages.litryn';
import publishingKeeps from '../../../../../examples/publishing-keeps.litryn';
import publishingParagraphs from '../../../../../examples/publishing-paragraphs.litryn';
import publishingBlank from '../../../../../examples/publishing-blank.litryn';
import publishing from '../../../../../examples/publishing-stories.litryn';
import archive from '../../../../../examples/editor-archive.litryn';
import prose100 from '../../../../../examples/editor-prose-100.litryn';
import quality from '../../../../../examples/editor-fit-comparison.litryn';
import book from '../../../../../examples/editor-book.litryn';
import plain from '../../../../../examples/starters/blank.litryn';
import formatting from '../../../../../examples/editor-formatting.litryn';
import hyphenation from '../../../../../examples/editor-hyphenation.litryn';
import danish from '../../../../../examples/editor-danish.litryn';
import microspacing from '../../../../../examples/editor-microspacing.litryn';
import optical from '../../../../../examples/editor-optical.litryn';
import authority from '../../../../../examples/editor-authority.litryn';
import typography from '../../../../../examples/editor-typography.litryn';
import headings from '../../../../../examples/headings.litryn';
import bellStreet from '../../../../../examples/bell-street.litryn';
import literalText from '../../../../../examples/literal-text.litryn';
import generatedReport from '../../../../../examples/generated-report.litryn';
import technicalArticle from '../../../../../examples/technical-article.litryn';
import taggedPublication from '../../../../../examples/tagged-publication.litryn';
import pageNumbers from '../../../../../examples/page-numbers.litryn';
import runningHeads from '../../../../../examples/running-heads.litryn';
import pageReferences from '../../../../../examples/page-references.litryn';
import dates from '../../../../../examples/dates.litryn';
import problems from '../../../../../examples/problems.litryn';
import tabs from '../../../../../examples/tabs.litryn';
// Its bytes exactly: a text import would turn the bytes that are not UTF-8 into U+FFFD.
import keptBytes from '../../../../../examples/kept-bytes.litryn' with { type: 'bytes' };
import dropCaps from '../../../../../examples/drop-caps.litryn';
import columnBalance from '../../../../../examples/column-balance.litryn';
import tracking from '../../../../../examples/tracking.litryn';
import fontCatalogue from '../../../../../examples/font-catalogue.litryn';
import multilingual from '../../../../../examples/multilingual.litryn';
import thaiLineBreaking from '../../../../../examples/thai-line-breaking.litryn';
import transforms from '../../../../../examples/transforms.litryn';
import variableFonts from '../../../../../examples/variable-fonts.litryn';
import sourceSerifVariable from '../../../../../examples/resources/SourceSerifVariable-Roman.ttf';
import fontCollection from '../../../../../examples/font-collection.litryn';
import tinosPair from '../../../../../examples/resources/Tinos-Pair.ttc';
import fontMargins from '../../../../../examples/font-margins.litryn';
import marginBounds from '../../../../../examples/resources/MarginBounds-Regular.ttf';
import indents from '../../../../../examples/indents.litryn';
import splitParagraphs from '../../../../../examples/split-paragraphs.litryn';
import endnotes from '../../../../../examples/endnotes.litryn';
import footnotes from '../../../../../examples/footnotes.litryn';
import desiredSpacing from '../../../../../examples/desired-spacing.litryn';
import tables from '../../../../../examples/tables.litryn';
import figureDrafts from '../../../../../examples/figure-drafts.litryn';
import copying from '../../../../../examples/copying.litryn';
import anchoredObjects from '../../../../../examples/anchored-objects.litryn';
import textWrap from '../../../../../examples/text-wrap.litryn';
import shapedFrames from '../../../../../examples/shaped-frames.litryn';
import frameAlignment from '../../../../../examples/frame-alignment.litryn';
import textOnAPath from '../../../../../examples/text-on-a-path.litryn';
import spanningParagraphs from '../../../../../examples/span.litryn';
import firstLine from '../../../../../examples/first-line.litryn';
import baselineGrid from '../../../../../examples/baseline-grid.litryn';
import discretionaryHyphens from '../../../../../examples/discretionary-hyphens.litryn';
import hyphenationRules from '../../../../../examples/hyphenation-rules.litryn';
import keeps from '../../../../../examples/keeps.litryn';
import breaks from '../../../../../examples/breaks.litryn';
import lineEndings from '../../../../../examples/line-endings.litryn';
import writingDirection from '../../../../../examples/writing-direction.litryn';
import swatches from '../../../../../examples/swatches.litryn';
import shapes from '../../../../../examples/shapes.litryn';
import lines from '../../../../../examples/lines.litryn';
import flowChart from '../../../../../examples/flow-chart.litryn';
import boxes from '../../../../../examples/boxes.litryn';
import callouts from '../../../../../examples/callouts.litryn';
import printColour from '../../../../../examples/print-colour.litryn';
import printReady from '../../../../../examples/print-ready.litryn';
import cmykProfile from '../../../../../examples/resources/litryn-cmyk.icc';
import routeMap from '../../../../../examples/resources/route-map.svg';
import openType from '../../../../../examples/opentype.litryn';
import scripts from '../../../../../examples/scripts.litryn';
import maths from '../../../../../examples/maths.litryn';
import exactDecimals from '../../../../../examples/exact-decimals.litryn';
import declaredCommands from '../../../../../examples/declared-commands.litryn';
import paragraphTypography from '../../../../../examples/paragraph-typography.litryn';
import sharedTypography from '../../../../../examples/typography-styles.litryn';
import styles from '../../../../../examples/styles.litryn';
import counters from '../../../../../examples/counters.litryn';
import ebookRiver from '../../../../../examples/ebook-river.litryn';
import scoring from '../../../../../examples/editor-scoring.litryn';
import continuation from '../../../../../examples/continuation.litryn';
import sharedValues from '../../../../../examples/shared-values.litryn';
import mixed from '../../../../../examples/mixed-publication/publication.litryn';
import mixedHouse from '../../../../../examples/mixed-publication/styles/house.litryn';
import mixedRiver from '../../../../../examples/mixed-publication/images/river.png';
import mixedTint from '../../../../../examples/mixed-publication/images/tint.png';
import mixedRegular from '../../../../../examples/mixed-publication/fonts/Tinos-Regular.ttf';
import mixedBold from '../../../../../examples/mixed-publication/fonts/Tinos-Bold.ttf';
import mixedItalic from '../../../../../examples/mixed-publication/fonts/Tinos-Italic.ttf';
import mixedSerif from '../../../../../examples/mixed-publication/fonts/SourceSerif4-Regular.ttf';
import layers from '../../../../../examples/layers.litryn';
import composition from '../../../../../examples/composition.litryn';
import fade from '../../../../../examples/resources/fade.png';
import fixedCapacity from '../../../../../examples/fixed-capacity.litryn';
import gradient from '../../../../../examples/resources/gradient.png';
import jpegImages from '../../../../../examples/jpeg-images.litryn';
import pngForms from '../../../../../examples/png-forms.litryn';
import riverGrey from '../../../../../examples/resources/river-grey.png';
import riverPalette from '../../../../../examples/resources/river-palette.png';
import river16 from '../../../../../examples/resources/river-16bit.png';
import riverInterlaced from '../../../../../examples/resources/river-interlaced.png';
import starPalette from '../../../../../examples/resources/star-palette.png';
import riverLinear from '../../../../../examples/resources/river-linear.png';
import blendModes from '../../../../../examples/blend-modes.litryn';
import shadowsAndGlows from '../../../../../examples/shadows-and-glows.litryn';
import harbour from '../../../../../examples/resources/harbour.jpg';
import star from '../../../../../examples/resources/star.png';
import harbourGrey from '../../../../../examples/resources/harbour-grey.jpg';
import harbourCmyk from '../../../../../examples/resources/harbour-cmyk.jpg';
import harbourTurned from '../../../../../examples/resources/harbour-turned.jpg';
import harbourWide from '../../../../../examples/resources/harbour-wide.jpg';
import harbourTiff from '../../../../../examples/resources/harbour.tif';
import harbourCmyk16 from '../../../../../examples/resources/harbour-cmyk16.tif';
import starTiff from '../../../../../examples/resources/star.tif';
import tiffImages from '../../../../../examples/tiff-images.litryn';
import placedPdf from '../../../../../examples/placed-pdf.litryn';
import leaflet from '../../../../../examples/resources/leaflet.pdf';
import leafletCover from '../../../../../examples/resources/leaflet-cover.pdf';
import placedSvg from '../../../../../examples/placed-svg.litryn';
import compass from '../../../../../examples/resources/compass.svg';
import chartLabel from '../../../../../examples/resources/chart-label.svg';
import tideSign from '../../../../../examples/resources/tide-sign.svg';
import harbourBanner from '../../../../../examples/resources/harbour-banner.svg';
import harbourArch from '../../../../../examples/resources/harbour-arch.svg';
import includedBook from '../../../../../examples/book/book.litryn';
import bookOne from '../../../../../examples/book/chapters/one.litryn';
import bookTwo from '../../../../../examples/book/chapters/two.litryn';
import editorial from '../../../../../examples/editorial-publication/publication.litryn';
import pressStyles from '../../../../../examples/editorial-publication/styles/press.litryn';
import extensionAuthority from '../../../../../examples/extension-authority.litryn';
import commandAttachment from '../../../../../examples/command-attachment.litryn';
import houseReport from '../../../../../examples/house-style/report.litryn';
import houseLetter from '../../../../../examples/house-style/letter.litryn';
import houseLibrary from '../../../../../examples/house-style/styles/house.litryn';
export interface Example {
    name: string;
    filename: string;
    /** Its text, or its exact bytes where they are not all UTF-8. */
    source: string | Uint8Array;
    tryThis: string;
    libraries?: { path: string; source: string }[];
    assets?: { path: string; bytes: string }[];
}
export const examples: Example[] = [
    {
        name: 'Mixed publication and its closure',
        filename: 'publication.litryn',
        source: mixed,
        libraries: [{ path: 'styles/house.litryn', source: mixedHouse }],
        assets: [
            { path: 'images/river.png', bytes: mixedRiver },
            { path: 'images/tint.png', bytes: mixedTint },
            { path: 'fonts/Tinos-Regular.ttf', bytes: mixedRegular },
            { path: 'fonts/Tinos-Bold.ttf', bytes: mixedBold },
            { path: 'fonts/Tinos-Italic.ttf', bytes: mixedItalic },
            { path: 'fonts/SourceSerif4-Regular.ttf', bytes: mixedSerif },
        ],
        tryThis:
            'Open File → Dependencies: every file has a path and an identity. Download the project: it compiles byte-identically to this directory.',
    },
    {
        name: 'Shared values',
        filename: 'Shared values.litryn',
        source: sharedValues,
        tryThis:
            'With Select objects, click a frame: Properties says which of its fields read a shared value. Under Shared values change margin to 1in and choose Change for all readers: both frames, the rule and the columns follow, one Undo step. In Source change \\lines(13) to \\lines(16): that frame grows by three lines, with nothing to trust.',
    },
    {
        name: 'Editorial publication',
        filename: 'Editorial publication.litryn',
        source: editorial,
        libraries: [{ path: 'styles/press.litryn', source: pressStyles }],
        assets: [
            { path: 'images/river.png', bytes: river },
            { path: 'images/gradient.png', bytes: gradient },
        ],
        tryThis:
            'Paste a few paragraphs into the dispatch: only its own pages grow, and Undo restores them. Choose the sidebar page in Pages, select its panel in Layers and press Forward: it moves one step up. In Source list dispatch before feature in reading-order: the figures renumber, and nothing on the pages moves.',
    },
    {
        name: 'Composition',
        filename: 'Composition.litryn',
        source: composition,
        assets: [
            { path: 'resources/river.png', bytes: river },
            { path: 'resources/river-brighter.png', bytes: riverBrighter },
            { path: 'resources/fade.png', bytes: fade },
        ],
        tryThis:
            'Select the top picture and choose Crop: drag inside the window to move the picture, or its edge to change the window. On the last page select the row’s group in Pages → Layers and choose Arrange Column: the shapes stand one above another.',
    },
    {
        name: 'Extension authority',
        filename: 'Extension authority.litryn',
        source: extensionAuthority,
        tryThis:
            'Click in each paragraph: the direct and forwarded text takes a caret, and what you type lands in the caller’s own source; the generated, repeated and withheld text takes none. Change kind: Warning to kind: Danger: the call is refused before its Lua runs. Change a letter in a command’s Lua: the calls wait for Trust and run this document again.',
    },
    {
        name: 'Command attachment',
        filename: 'Command attachment.litryn',
        source: commandAttachment,
        tryThis:
            'Move the opening brace of \\strong{bold again} to the next line. The words stay bold. Add a blank line there, check Problems, then Undo.',
    },
    {
        name: 'House style: report',
        filename: 'House report.litryn',
        source: houseReport,
        libraries: [{ path: 'styles/house.litryn', source: houseLibrary }],
        tryThis:
            'In File → Dependencies…, press Edit on house, change font-size: 11pt in body to 13pt and press Apply to this library: the report’s text grows, its own Source and Undo untouched. Open in Source opens the library in its own session, the preview still this report; Back to document returns. In Source type \\house. to complete the library’s commands.',
    },
    {
        name: 'House style: letter',
        filename: 'House letter.litryn',
        source: houseLetter,
        libraries: [{ path: 'styles/house.litryn', source: houseLibrary }],
        tryThis:
            'The same library file under another qualifier, office. Download project keeps the document and its library’s exact bytes together; reopening it preserves their identities and asks for trust again.',
    },
    {
        name: 'Paragraph typography',
        filename: 'Paragraph typography.litryn',
        source: paragraphTypography,
        tryThis:
            'Click in a Body paragraph: Properties names its style, and each field’s mark says where its value comes from. Choose Off for Hyphenation: the mark reads Written on this paragraph, and Reset in its menu removes it. Type → New Style from Preset… makes a style from Book body.',
    },
    {
        name: 'Shared typography styles',
        filename: 'Shared typography styles.litryn',
        source: sharedTypography,
        tryThis:
            'The title, article and caption are three frames on one page, each holding its own text in a source-owned named style. Open Styles to inspect the declarations. The checked SDK demonstration changes only Body’s automatic hyphen penalty, then proves Undo/Redo and an independent layout agreeing. Use Paragraph typography for mixed styles within one story.',
    },
    {
        name: 'Styles',
        filename: 'Styles.litryn',
        source: styles,
        tryThis:
            'Put the Source caret in the \\list(kind: numbered, style: steps) header, right-click quiet in the Styles dock and choose Apply to Element. The items turn small and grey. Choose Type → Edit Style…, pick Document and type 10pt in Character › Size: the text shrinks wherever a style sets no size.',
    },
    {
        name: 'Counters',
        filename: 'Counters.litryn',
        source: counters,
        tryThis:
            'Figures read Figure 1.1, the label in its own style (label-style: label), and restart at each chapter; plates count apart, Plate I, Plate II. Click in the item Compare it with last week’s., type roman in Properties › Numbering and press Enter: the items read i., ii., iii.',
    },
    {
        name: 'EPUB book',
        filename: 'EPUB book.litryn',
        source: ebookRiver,
        assets: [{ path: 'resources/river.png', bytes: river }],
        tryThis:
            'Choose File → Export… and press Download EPUB: an EPUB 3 book whose text reflows to the reader’s screen, its chapters in its table of contents, its faces cut to the text and renamed. The dialog says the drawn tide chart is shown as its alternative text. Download HTML (.zip) writes the same text as a web page.',
    },
    {
        name: 'Typography preferences',
        filename: 'Typography preferences.litryn',
        source: scoring,
        tryThis:
            'Open File → Document Settings and under Composition set Hyphen penalty to 100000: Source changes that one value, and a hyphen becomes the composer’s last choice, never forbidden.',
    },
    {
        name: 'Declared commands',
        filename: 'Declared commands.litryn',
        source: declaredCommands,
        tryThis:
            'In Source type a backslash on a new line of the text: marked and note are offered first, read from their \\command signatures without running them, and after \\note(kind: the choices are. Rest the pointer on a name to read what it is. Change \\let(fine: 9pt) to 12pt: the third note follows; change \\inset(2) to \\inset(4): the margin widens.',
    },
    {
        name: 'Exact decimals',
        filename: 'Exact decimals.litryn',
        source: exactDecimals,
        tryThis:
            'Each \\tenths line is Lua arithmetic on lengths, and it reads “Tenths add to exactly 0.3, and a third is 0.333333333.”: a Lua number meets the page as an exact decimal. In Source change \\tenths(size: 0.1in + 3pt) to \\tenths(size: 14pt): that line grows.',
    },
    {
        name: 'Layers',
        filename: 'Layers.litryn',
        source: layers,
        tryThis:
            'Choose page 1 in Pages: Layers lists its objects, front at the top. Select the Line and press Backward, or select the Group, type 1/4 in Move ΔX and press Move: each is one source edit and one Undo step, while Hide, Lock and Isolate change only this workspace.',
    },
    {
        name: 'Continuous pages',
        filename: 'Continuous pages.litryn',
        source: continuation,
        tryThis:
            'Type at the end of the guide until its last page fills: a new guide page appears before the back page, and Undo takes it away. Click a guide page in Pages and type 4in in Top margin under Text flow: every guide page follows.',
    },
    {
        name: 'Fixed capacity',
        filename: 'Fixed capacity.litryn',
        source: fixedCapacity,
        tryThis:
            'The story is overset, so export is blocked. Select its frame and press Fit frame to text, which writes its height, or Extend to fit, which adds pages and frames after the first page; each is one Undo step.',
    },
    {
        name: 'Field Notes — four pages',
        filename: 'Field Notes.litryn',
        source: fieldNotes,
        assets: [{ path: 'resources/river.png', bytes: river }],
        tryThis:
            'On page 2, click in the article and type: it runs on through its frames on pages 3 and 4, and Undo restores the bytes. With Select objects, click its first frame, change Height (in) and press Apply geometry: the article composes again. Under File → Export…, press Preflight, then Download PDF.',
    },
    {
        name: 'Text in a frame',
        filename: 'Text in a frame.litryn',
        source: frameText,
        tryThis:
            'The headline and the caption are written inside their own \\frame(…){…}; the article runs through the two columns its through: list names. Click the headline and type: only the headline’s braces change in Source.',
    },
    {
        name: 'Reusable header',
        filename: 'Reusable header.litryn',
        source: reusableHeader,
        tryThis:
            'Each of the three uses of the brand artwork has its own title. In Pages choose the back page. In Layers select the lower brand and enter 3.5in in its rule input. Only that use’s rule lengthens. In the text flow’s \\folio entry change "Page" to "Folio" and check every footer.',
    },
    {
        name: 'Page settings',
        filename: 'Page settings.litryn',
        source: pageSettings,
        tryThis:
            'The document says the paper, margins, decorations and footer once, and the notes say only what differs. Click a notes page in Pages and choose A4 in Paper under Text flow: only the notes’ pages turn A4; in Source change size: a5 to a4 and every page follows.',
    },
    {
        name: 'Spread',
        filename: 'Spread.litryn',
        source: spread,
        assets: [{ path: 'resources/river.png', bytes: river }],
        tryThis:
            'Two pages stand side by side, with one photograph across the spine and tints that bleed only at the outer edges. In Pages → Layers → Document layers press Hide on art: every page’s tint goes, in this workspace only; in Source write \\spread(arrange: column) and the second page stands under the first.',
    },
    {
        name: 'OpenType',
        filename: 'OpenType.litryn',
        source: openType,
        assets: [
            { path: 'mixed-publication/fonts/SourceSerif4-Regular.ttf', bytes: mixedSerif },
            { path: 'mixed-publication/fonts/Tinos-Regular.ttf', bytes: mixedRegular },
        ],
        tryThis:
            'prose sets digits: oldstyle, so 1874 stands among the lowercase; RNLI is in small capitals and 3/4 one fraction glyph. Choose Type → Edit Style…, pick prose and type lining in Figures: every date stands tall.',
    },
    {
        name: 'Scripts',
        filename: 'Scripts.litryn',
        source: scripts,
        assets: [
            { path: 'mixed-publication/fonts/SourceSerif4-Regular.ttf', bytes: mixedSerif },
            { path: 'mixed-publication/fonts/Tinos-Regular.ttf', bytes: mixedRegular },
        ],
        tryThis:
            'Click just after the 2 of H₂O and type 4 to get H_{24}O. Select the 2 of CO₂ and press Ctrl+= twice to remove and restore the subscript. Choose Type → 1.5 Line Spacing to set leading to 1.8em, then Undo. Source Serif uses its own superior and inferior figures. Tinos makes its scripts smaller and shifts them.',
    },
    {
        name: 'Maths',
        filename: 'Maths.litryn',
        source: maths,
        tryThis:
            'Click just after the hypotenuse’s square root and press Backspace: the whole maths goes in one step. In Source change \\frac{n(n+1)}{2} to \\frac{n^2+n}{2}: the page follows. On an empty Source line, Insert → Equation writes \\equation{} with the caret inside.',
    },
    {
        name: 'Swatches',
        filename: 'Swatches.litryn',
        source: swatches,
        tryThis:
            'Colours are named once with \\let and used by name. Select the rust marker and choose sand from the list of Colour in Properties: Source writes fill: sand; under Shared values change rust and press Change for all readers, and every reader follows.',
    },
    {
        name: 'Shapes',
        filename: 'Shapes.litryn',
        source: shapes,
        tryThis:
            'Choose Draw ellipse and drag on the page: Source writes an \\ellipse(…) that draws its black outline; choose rust from the list of Colour in Properties and it writes fill: rust, a plain rust ellipse. In Pages → Layers, under Shapes and artwork, rename leaf and press Rename: the \\let and both leaves follow.',
    },
    {
        name: 'Flow chart',
        filename: 'Flow chart.litryn',
        source: flowChart,
        tryThis:
            'Type a few words into a box: it grows, and its lines follow. Choose Draw line, press in one box and release in another: the line stays tied to both. Double-click a line to write its label; drag its end to another box, or its first turn up and down.',
    },
    {
        name: 'Lines',
        filename: 'Lines.litryn',
        source: lines,
        tryThis:
            'Select the dotted ellipse and choose Dash Dashed in Properties: Source writes dash: [3pt, 2pt]. Draw a line, set its Stroke width (pt) to 0.5 and End to Arrow; on the second page select the note’s frame and choose Edge Left with Edge stroke rust.',
    },
    {
        name: 'Boxes',
        filename: 'Boxes.litryn',
        source: boxes,
        tryThis:
            'Select the sand box and type 10 in Corner (pt) in Properties: Source writes corner: 10pt; choose Corners Top right and type 0 for a square corner, or empty it for the other three alone. Select the note’s frame and choose Fill sand and Stroke ink: its text keeps its lines.',
    },
    {
        name: 'Callouts',
        filename: 'Callouts.litryn',
        source: callouts,
        tryThis:
            'A paragraph box is a style: fill:, stroke:, corner: and inset: draw a box behind its text. Choose Type → Edit Style…, pick callout and type 6pt in Paragraph rules and box › Inset: every callout’s lines move in; pick ruled and type rust in Rule below for a bottom edge.',
    },
    {
        name: 'Print colour',
        filename: 'Print colour.litryn',
        source: printColour,
        tryThis:
            'With Select objects, click the clay disc and choose shallow from the list of Colour: Source writes fill: shallow. Type 0 60 80 10 in CMYK, then choose Fill for Overprint: the PDF prints it over the water, while the screen is an sRGB preview. With nothing selected, Choose File… under Properties › Paper and output › CMYK profile names an ICC profile for the PDF.',
    },
    {
        name: 'Print-ready',
        filename: 'Print-ready.litryn',
        source: printReady,
        assets: [
            { path: 'resources/litryn-cmyk.icc', bytes: cmykProfile },
            { path: 'resources/harbour.jpg', bytes: harbour },
            { path: 'resources/route-map.svg', bytes: routeMap },
        ],
        tryThis:
            'Under File → Export…, Download PDF/X-4 writes PDF/X-4 for a press, its output intent the document’s CMYK profile, and the route map’s exact black prints on the black plate alone. Clear Properties › Document › Title and it writes nothing, saying a PDF/X-4 needs a title.',
    },
    {
        name: 'Page numbers',
        filename: 'Page numbers.litryn',
        source: pageNumbers,
        tryThis:
            'The cover shows no number, the preface counts ii, and the chapter starts again at 1. Click the preface page and choose I, II, III in Properties’ Numbering: Source writes numbering:upper-roman and the folio reads II; on a chapter page, Format… with x-{n} makes the folios read Page x-1 of x-2.',
    },
    {
        name: 'Running heads',
        filename: 'Running heads.litryn',
        source: runningHeads,
        tryThis:
            'Page 2’s head shows its chapter and the first section that begins on it, read from the headings. Choose Page → Decorations…, the artwork head and its frame section, set Heading level to 2 and Which heading to Last on the page and press Insert running head: each head adds the last section on its page.',
    },
    {
        name: 'Dates',
        filename: 'Dates.litryn',
        source: dates,
        tryThis:
            'Each date is today’s, the long one in its text’s language: English, Danish, French. In Source write date: "2026-12-14" in \\document and every date becomes that day. Click after “Dear Ms Ward,” and choose Insert › Date…: the formats show today; Insert writes it as text, and with Update when the document opens it writes \\today.',
    },
    {
        name: 'Page references',
        filename: 'Page references.litryn',
        source: pageReferences,
        tryThis:
            'Page 1 gives the page of the weir, the ford and the estuary with \\ref(…, show: page), and the contents lists each chapter with its page. In Source paste the weir section’s last paragraph twice more: the section runs onto another page, and every page reference and the contents follow.',
    },
    {
        name: 'Problems',
        filename: 'Problems.litryn',
        source: problems,
        tryThis:
            'Click the mark on \\hilight and choose Remove the command and keep its text: the mark goes, one Undo step. Under File → Export…, Download PDF asks first: Show problems opens the list, and Export anyway writes the PDF as the page composes. In Source delete \\hilight{ and its }, and close the \\emph after “markets”: the problems go.',
    },
    {
        name: 'Kept bytes',
        filename: 'Kept bytes.litryn',
        source: keptBytes as unknown as Uint8Array,
        tryThis:
            'The menu was saved in Latin-1: each “é” is the one byte E9, which the page shows as a replacement character and Problems lists, and Source as a box reading E9. Put the page’s caret after one and press Backspace, then type é: the problem goes. A NUL byte after “6.50” stays a box in Source. Saving keeps every other byte as it was.',
    },
    {
        name: 'Tabs',
        filename: 'Tabs.litryn',
        source: tabs,
        tryThis:
            'The programme’s rows line up at tab-stops: [18mm, 55mm]: change the first stop to 30mm in Source and every row’s second column moves. Put the Source caret after 9:00 and choose Insert → Tab: Source writes \\tab. The timetable’s times end at the right edge after a dotted leader.',
    },
    {
        name: 'Drop caps',
        filename: 'Drop caps.litryn',
        source: dropCaps,
        tryThis:
            'The opening O stands three lines deep. Click just before it and type W: the W is the cap now. Choose Type → Edit Style…, pick opening and type 2 in Drop cap › Drop cap lines: the caps are two lines deep.',
    },
    {
        name: 'Balanced columns',
        filename: 'Balanced columns.litryn',
        source: columnBalance,
        tryThis:
            'Page 2’s two columns end level. Choose a notes page in Pages and turn off Properties › Text flow › Balance the last page: page 2 fills its left column first. With Select objects, click the summary frame and choose black for Column rule: its gutters hold rules.',
    },
    {
        name: 'Tracking',
        filename: 'Tracking.litryn',
        source: tracking,
        tryThis:
            'The title, tracking: 0.1em, stands apart and still centred; the open paragraph holds fewer words on a line and the tight one more. Choose Type → Edit Style…, pick open and type 0.06em in Character › Tracking: the paragraph breaks again.',
    },
    {
        name: 'Transforms',
        filename: 'Transforms.litryn',
        source: transforms,
        tryThis:
            'The title is scaled wider, a figure raised, a paragraph condensed, a phrase taller and another slanted, with the leading unchanged. Choose Type → Edit Style…, pick condensed and type 70% in Horizontal scale: the paragraph breaks again; pick leaning and type -8deg in Slant.',
    },
    {
        name: 'Variable fonts',
        filename: 'Variable fonts.litryn',
        source: variableFonts,
        assets: [{ path: 'resources/SourceSerifVariable-Roman.ttf', bytes: sourceSerifVariable }],
        tryThis:
            'One variable font draws every weight its axis holds: the title is 300, the kicker 650, and the last line steps from 200 to 900. Choose Type → Edit Style…, pick heavy and type 620 in Character › Weight: those words lighten.',
    },
    {
        name: 'Font collection',
        filename: 'Font collection.litryn',
        source: fontCollection,
        assets: [{ path: 'resources/Tinos-Pair.ttc', bytes: tinosPair }],
        tryThis:
            'One file, Tinos-Pair.ttc, holds Tinos Regular and Tinos Bold, and each \\font names its face by index:. In Source change index: 1 to index: 2: the \\font is refused, since the file holds no third face. File → Dependencies… → Add font files… with a collection declares each of its faces.',
    },
    {
        name: 'Indents',
        filename: 'Indents.litryn',
        source: indents,
        tryThis:
            'The book paragraphs start 6mm in, the pull quote stands between two 15mm indents, the glossary entries hang, and the list at the end stands a step in from the block round it. Choose Type → Edit Style…, pick Document and type 12pt in Paragraph › First-line indent: the indented first lines move.',
    },
    {
        name: 'Split paragraphs',
        filename: 'Split paragraphs.litryn',
        source: splitParagraphs,
        tryThis:
            'The ingredients stand in two lanes side by side; press Down from the first lane’s foot and the caret goes on to the second lane’s top. Choose Type → Edit Style…, pick ingredients and type 3 in Columns: span and split › Split (lanes): the list stands in three lanes.',
    },
    {
        name: 'Footnotes',
        filename: 'Footnotes.litryn',
        source: footnotes,
        tryThis:
            'Click in a note at the page’s foot and type: Source writes it inside that \\footnote{…}. Put the Source caret after “corn” and choose Insert → Footnote (Ctrl+Alt+F): an empty note 1 stands at the foot, and the others renumber.',
    },
    {
        name: 'Endnotes',
        filename: 'Endnotes.litryn',
        source: endnotes,
        tryThis:
            'Click in a note under Notes and type: Source writes it inside that \\endnote{…}, in the paragraph above. Put the Source caret after “corn” and choose Insert → Endnote (Ctrl+Alt+D): an empty note 1 stands under Notes, and the others renumber.',
    },
    {
        name: 'Desired spacing',
        filename: 'Desired spacing.litryn',
        source: desiredSpacing,
        tryThis:
            'The justified and the ragged paragraphs both set their spaces at 90%; only the justified one widens them. In File → Document Settings, set Composition › Word spacing Desired to 100: every paragraph breaks again.',
    },
    {
        name: 'Figure drafts',
        filename: 'Figure drafts.litryn',
        source: figureDrafts,
        tryThis:
            'Open Outline. Figures 1 and 2 say No picture. Edit the caption of Figure 2 on the page. In Source, copy the rectangle from Figure 3 into the empty braces of Figure 1. Its warning clears and the numbers stay the same. Undo and export a PDF to see which parts of each figure appear.',
    },
    {
        name: 'Anchored objects',
        filename: 'Anchored objects.litryn',
        source: anchoredObjects,
        assets: [{ path: 'resources/star.png', bytes: star }],
        tryThis:
            'Figures, groups, an image and a table are written in the text. Figure 1 and the table are anchored above, on their own lines where they are written, centred as every object on its own lines is; the slipway mark is anchored bottom (anchor: bottom, align: end): it stands at the foot of the column, at its end, in the column of the line written after it. The green post, a figure with no caption, is anchored outside: a margin note in the right margin beside the last paragraph, moving no text. The second paragraph holds three groups and an image in their lines (no anchor, or anchor: inline): a red can and a green cone at their artworks’ own size, a star scaled to 9pt high, and a tall beacon whose line grows to hold it. Click the figure and open Structure: set Align to End and apply, and it moves to the column’s end, one Undo step; set Anchor to Top of column and apply, and it goes with its caption to the column’s top, above the heading, one Undo step. Click the green post and set its Anchor to Inside margin: it moves to the left margin. On the second page, in two columns, the fairway buoy spans both (span: all); click Figure 3 and set Span to All columns: it stands across them with its caption, one Undo step. Click after the red can and press Backspace: the whole group command goes in one Undo step. Type a few words before the heading: every object moves with its text; the slipway mark stays at the foot until its line goes on to the next page. In Source, make the green post width: 20mm: it would leave the page, so it is left out, marked where it would stand and listed in Problems. Make the can artwork’s rectangle 6mm wide: the red can in its line widens with it. Put the Source caret between two words and press Image in text: the star stands there at its file’s size. On the last page the mooring buoy, anchor: top with wrap: bounds, takes no room: the quay’s first lines keep to its left. Click it with Select objects and press Above and below in the toolbar: the text starts below it, one Undo step.',
    },
    {
        name: 'Text wrap',
        filename: 'Text wrap.litryn',
        source: textWrap,
        assets: [
            { path: 'resources/harbour.jpg', bytes: harbour },
            { path: 'resources/star.png', bytes: star },
        ],
        tryThis:
            'With Select objects click the sand harbour office and press Above and below in the toolbar: the lines beside it go below it; undo, type 12 in Gap and the text stands further off. Properties, the Object menu and a right click have the same choices under Text wrap, for a group, a use of an artwork and a decoration too, and the star on page 5 has the text follow its shape.',
    },
    {
        name: 'Shaped frames',
        filename: 'Shaped frames.litryn',
        source: shapedFrames,
        tryThis:
            'The oval basin is a frame with shape: \\ellipse(…), and the quay below takes a declared outline, shape: bay. With Select objects click the oval and set Shape in Properties to Rectangle: the text takes the whole box; choose bay or slip and it takes that outline.',
    },
    {
        name: 'Frame alignment',
        filename: 'Frame alignment.litryn',
        source: frameAlignment,
        tryThis:
            'With Select objects click the blue card: Vertical align in Properties reads Center; choose Top and the title rises to the top inset, Bottom and it sinks to the foot. Select the guide and set First baseline to Fixed with 24 in First baseline (pt): each column’s first line stands 24 points below the inset.',
    },
    {
        name: 'Text on a path',
        filename: 'Text on a path.litryn',
        source: textOnAPath,
        tryThis:
            'With Select objects click the greeting: Shape in Properties reads Along harbour-arc; set Path side to Bottom and it turns over, Path align to Ascender and it hangs from the curve. With Edit text click before its W and type: the words move along the arc.',
    },
    {
        name: 'Tables',
        filename: 'Tables.litryn',
        source: tables,
        tryThis:
            'Click in a cell and type: the cell and its row grow as needed, and a | you type is written \\|. Click in “06:12”, press Shift+Right into “2.4 m” and choose Type → Merge Table Cells: Source writes \\cell(span: 2){…}. Table 7 breaks between rows into the next column and page, its header row repeated.',
    },
    {
        name: 'Spanning paragraphs',
        filename: 'Spanning paragraphs.litryn',
        source: spanningParagraphs,
        tryThis:
            'The title and the quote stand across all three columns, the text balanced above and below the quote. Choose Type → Edit Style…, pick quote and type 2 in Columns: span and split › Span: the quote stands across two columns.',
    },
    {
        name: 'First-line styles',
        filename: 'First-line styles.litryn',
        source: firstLine,
        assets: [{ path: 'mixed-publication/fonts/SourceSerif4-Regular.ttf', bytes: mixedSerif }],
        tryThis:
            'The first line of each opening is in small capitals, wherever composition ends it: click at its start and type a few words, and the small capitals follow the new first line. Choose Type → Edit Style…, pick opening and choose capital in First line › First line style: the first lines turn red.',
    },
    {
        name: 'Baseline grid',
        filename: 'Baseline grid.litryn',
        source: baselineGrid,
        tryThis:
            'The two columns’ lines stand level across the gutter on a 12pt grid. View → Baseline Grid shows the grid on screen. Choose Type → Edit Style…, pick quote and choose Off for Baseline grid › Align to baseline grid: the quote is set at its own leading.',
    },
    {
        name: 'Discretionary hyphens',
        filename: 'Discretionary hyphens.litryn',
        source: discretionaryHyphens,
        tryThis:
            'harbour\\-master and moor\\-ings break at their marks, though the columns do not hyphenate. Put the Source caret inside a word and choose Insert → Discretionary Hyphen: Source writes \\-, and the word may break there.',
    },
    {
        name: 'Font catalogue',
        filename: 'Font catalogue.litryn',
        source: fontCatalogue,
        tryThis:
            'Every family here is the release’s own, named with no \\font and no file. Choose Type → Edit Style…, pick Document, choose Crimson Pro in Font family and press Enter: the text is set in it.',
    },
    {
        name: 'Multilingual text',
        filename: 'Multilingual text.litryn',
        source: multilingual,
        tryThis:
            'The Thai is Noto Serif Thai, and every other script takes its Noto face, Japanese and Traditional Chinese each their region’s forms. In Source remove language: "zh-Hant" from traditional: the paragraph takes the Simplified forms, and Problems asks for a language.',
    },
    {
        name: 'Thai line breaking',
        filename: 'Thai line breaking.litryn',
        source: thaiLineBreaking,
        tryThis:
            'Thai, Lao, Khmer and Burmese use word lists to find breaks between words written without spaces. In Source change the text flow’s margin from 14mm to 24mm. Check that each new line ends between words.',
    },
    {
        name: 'Hyphenation rules',
        filename: 'Hyphenation rules.litryn',
        source: hyphenationRules,
        tryThis:
            'The careful paragraph leaves no fewer than five letters after a hyphen, so registers stays whole. Choose Type → Edit Style…, pick careful and type 2 in Hyphenation › Letters after: registers breaks again. File → Document Settings › Hyphenation exceptions holds the document’s own word breaks. Pick closing in Edit Style… and set Paragraph › Alignment to Justify, last line at the end: the closing paragraph’s last line moves to the right edge.',
    },
    {
        name: 'Keeps',
        filename: 'Keeps.litryn',
        source: keeps,
        tryThis:
            'Each heading keeps with the first two lines of its text, and the notice opens page 2 whole. Choose Type → Edit Style…, pick notice and set Keeps and breaks › Keep lines together to Off: three of its lines stay on page 1.',
    },
    {
        name: 'Breaks',
        filename: 'Breaks.litryn',
        source: breaks,
        tryThis:
            'The moorings paragraph opens the second column and The slipway page 2, each after a \\break. Click at the start of the moorings paragraph and press Backspace: the column break goes, and the paragraph follows the first. Undo. Click before “High water” and press Ctrl+Enter: Source writes \\break(page), and the rest of the paragraph starts a page.',
    },
    {
        name: 'Line endings',
        filename: 'Line endings.litryn',
        source: lineEndings,
        tryThis:
            'The title breaks into three even lines, and the first column ends on “Visiting”, whole. Click in the title and set Properties › Justification › Balance ragged lines to Off: “Yachts” stands alone on its last line. Undo. Click in the moorings paragraph and set Hyphenation › Hyphenate across to Columns and pages: the column ends “Visit-” instead.',
    },
    {
        name: 'Writing direction',
        filename: 'Writing direction.litryn',
        source: writingDirection,
        tryThis:
            'Each paragraph reads as its first strong letter does: the English start at the left, the Hebrew at the right. Click in the paragraph under the heading and choose Right to left for Properties › Paragraph › Direction: Source writes \\block(direction:rtl){…}, and its lines move to the right edge.',
    },
    {
        name: 'Facing pages',
        filename: 'Facing pages.litryn',
        source: facingPages,
        tryThis:
            'With binding: left every page has a side, the margins mirror about the spine, and each chapter opens on a right page, after a blank one where needed. In Source delete the line \\heading(level: 1){Spreads}: the blank page goes.',
    },
    {
        name: 'Document layers',
        filename: 'Document layers.litryn',
        source: documentLayers,
        tryThis:
            'The stamp is listed first in the decorations yet paints above the text, because its group is on the notes layer. In Source swap the plate’s background and notes groups: Problems locates the children out of the declared order.',
    },
    {
        name: 'Non-printing layers',
        filename: 'Non-printing layers.litryn',
        source: nonPrinting,
        tryThis:
            'The yellow note is on the non-printing notes layer: it shows here and is in no export. In File → Document Settings, under Layers, turn off notes non-printing: the next export prints it.',
    },
    {
        name: 'Decorations',
        filename: 'Decorations.litryn',
        source: decorations,
        tryThis:
            'Both pages carry the editorial artwork, read-only. Choose Page → Decorations…, the second page and the artwork band, and press Add decoration: the band paints across that page, and Remove last decoration takes it off.',
    },
    {
        name: 'Master pages',
        filename: 'Master pages.litryn',
        source: masterPages,
        tryThis:
            'Select page 1, choose Page › Decorations…, furniture and Detach a copy: the rule and the folio become the page’s own. Select the blue picture, choose fade in Mask and press Apply mask: it paints through the ellipse.',
    },
    {
        name: 'Paragraph keeps (development)',
        filename: 'Paragraph keeps.litryn',
        source: publishingKeeps,
        tryThis:
            'Choose Type → Edit Style…, pick body and type 2 in Keeps and breaks › Lines before a split: the split paragraph would leave one line under the lead, so it moves to the larger frame. Type 0 again, then 1 in Keep with next (lines): the chain story’s two paragraphs move to the lower frame together.',
    },
    {
        name: 'Paragraph styles (development)',
        filename: 'Paragraph styles.litryn',
        source: publishingParagraphs,
        tryThis:
            'Click in “Body paragraph.”, right-click caption in the Styles dock and choose Apply to Paragraph: Source writes \\block(caption){…}, and the paragraph is 18pt italic. In Type → Edit Style…, set caption’s Keeps and breaks › Break before to Column: the styled paragraph starts the next column.',
    },
    {
        name: 'Blank publication (development)',
        filename: 'Blank publication.litryn',
        source: publishingBlank,
        tryThis:
            'Click the empty frame and type: the story held only \\blankline. With Select objects click the frame and change its Width (in) with Apply geometry, then Undo.',
    },
    {
        name: 'Publication stories (development)',
        filename: 'Publication stories.litryn',
        source: publishing,
        tryThis:
            'Click in the caption, right-click caption in the Styles dock and choose Apply to Story: Source writes text-style:caption on its story. Select “A short”, right-click caption and choose Apply to Selected Text: Source writes \\format(caption){A short}.',
    },
    {
        name: 'Plain editing',
        filename: 'Plain editing.litryn',
        source: plain,
        tryThis:
            'Type in the empty story, then edit from Source. Text continues onto new pages; Pages labels them text · N and keeps them read-only. Choose one: Properties changes their margins or columns. Undo uses the same document history and restores the page count.',
    },
    {
        name: 'Formatting',
        filename: 'Formatting.litryn',
        source: formatting,
        tryThis:
            'Select a word and press Strike (Ctrl+Shift+X) or Underline (Ctrl+U): Source writes \\strike{…} or \\underline{…}, and pressing it again takes it away. In Source change the numbers in \\color(r: 160, g: 40, b: 20), or change thin in \\space(thin) to em: the page follows.',
    },
    {
        name: 'Copying and pasting',
        filename: 'Copying and pasting.litryn',
        source: copying,
        assets: [{ path: 'resources/star.png', bytes: star }],
        tryThis:
            'Select an hour later on the page, press Ctrl+C, click after Paste here. and press Ctrl+V: the bold comes along. Copy the formula, the star, the list or the table the same way, or paste them into another document; press Ctrl+Shift+V for the text alone.',
    },
    {
        name: 'English spacing',
        filename: 'English spacing.litryn',
        source: typography,
        tryThis:
            'Open Typography. Compare Start and Justify, then set word spacing max to 100 and 200. Inspect adjusted spaces under Developer diagnostics. Undo, download and reopen the source.',
    },
    {
        name: 'English automatic breaks',
        filename: 'English automatic breaks.litryn',
        source: hyphenation,
        tryThis:
            'The narrow body selects a real break in hyphenation with the supplied Tinos fonts. Select across both displayed parts and replace the word; Undo restores it. In Typography turn Auto off, Undo, then change language to ja, which has no hyphenation patterns, to see the unavailable-language count. Download and reopen: no display mark is added to source.',
    },
    {
        name: 'Danish typography',
        filename: 'Danish typography.litryn',
        source: danish,
        tryThis:
            'Inspect selected automatic breaks in real Danish prose, including København, æbler and blåbær. Edit on later pages, Undo, and compare Auto off. da-DK finds the same Danish patterns.',
    },
    {
        name: 'Glyph scaling and letter spacing',
        filename: 'Glyph scaling and letter spacing.litryn',
        source: microspacing,
        tryThis:
            'Open File → Document Settings: under Composition, justified lines adjust glyph widths (Glyph scaling 99 to 101) and letter spacing, not spaces. Set Glyph scaling Min and Max to 100: letter spacing alone takes up the width.',
    },
    {
        name: 'Optical edges',
        filename: 'Optical edges.litryn',
        source: optical,
        tryThis:
            'Compare Optical margin alignment Off and On. The first line has nonzero allowances at both physical edges and zero residual with the supplied fonts. Inspect quotation marks, commas and parentheses. The final short line aligns only its start edge; set its Alignment to End and its closing quotation mark hangs past the right margin. In the drop-cap paragraph, the line beside the cap starts at its edge, where its opening quotation mark would hang anywhere else. Asymmetric margins remain fixed. Select and edit the overhanging punctuation, then Undo.',
    },
    {
        name: 'Font margins',
        filename: 'Font margins.litryn',
        source: fontMargins,
        assets: [
            { path: 'resources/MarginBounds-Regular.ttf', bytes: marginBounds },
            { path: 'resources/Tinos-Pair.ttc', bytes: tinosPair },
        ],
        tryThis:
            "Litryn Margin Bounds, a demonstration font, carries its own optical margin amounts: its quotation marks, full stops and hyphens hang farther than the same marks in the Tinos paragraph below, which take microtype's. The third paragraph lists its own amounts: click in it and, under Properties › Justification › Protrusion amounts, set the first row's Right to 50: its full stops and commas hang half as far. Undo.",
    },
    {
        name: 'Mixed formatting and authority',
        filename: 'Mixed formatting and authority.litryn',
        source: authority,
        tryThis:
            'Edit story text and the unique forwarded input. Generated and repeated output stay read-only. Select formatted words and inspect combining/bidi endpoints; an ambiguous local endpoint may refuse. Apply a typography preset, Undo, and verify these permissions remain unchanged.',
    },
    {
        name: 'Fit-aware prose',
        filename: 'Fit-aware prose.litryn',
        source: quality,
        tryThis:
            'Problems warns that this paragraph sets lines beyond its tolerance: choose the warning to select its first such line. The lines are set all the same, and export writes them. Delete words until the paragraph is one line: the warning goes.',
    },
    {
        name: 'Book',
        filename: 'Book.litryn',
        source: book,
        tryThis:
            'The original English spacing body uses the Book settings: Auto hyphenation, glyph scaling and optical margin alignment. Inspect the fitting and work counters. Edit from either pane and Undo. Work and publication limits remain enforced; a refusal preserves source/history.',
    },
    {
        name: '100 prose paragraphs',
        filename: '100 prose paragraphs.litryn',
        source: prose100,
        tryThis:
            'This fixed source requests Auto hyphenation, glyph scaling and optical margin alignment. Edit first, middle and later prose; the story continues onto new pages as it grows and Undo restores the page count. Give letter spacing a range in Typography. Download preserves the exact source; layout adds no Undo entry.',
    },
    {
        name: 'Archive prose',
        filename: 'Archive prose.litryn',
        source: archive,
        tryThis:
            'Edit the opening, For a moment, and the closing paragraph with the authored typography. Undo and Download preserve exact source. Waiting, scrolling and saving never change layout.',
    },
    {
        name: 'Generated report',
        filename: 'Generated report.litryn',
        source: generatedReport,
        tryThis:
            'The Outline lists the generated sections, figures and Table 1 in logical order beside the authored headings. Click in the sentence under a generated heading and type: it lands in that \\section call. In Source swap two \\section calls: every number and reference follows. Add a note to a finding in the Lua table and press Trust and run this document: its list, chart and table row follow.',
    },
    {
        name: 'Technical article',
        filename: 'Technical article.litryn',
        source: technicalArticle,
        tryThis:
            'Click in a list item and type: the text goes into the item, while its number takes no caret. Choose Insert → Reference…, type usage and choose Its title: the reference reads Using. With the caret in a heading, change its id in Properties and press Rename id: every reference follows, one Undo step.',
    },
    {
        name: 'Headings',
        filename: 'Headings.litryn',
        source: headings,
        tryThis:
            'Click in a plain paragraph and choose Insert → Heading 2 (Ctrl+Alt+2): it becomes a level-2 heading, one Undo step. Choose Type → Edit Style…, pick for \\heading(level: 2) and type 20pt in Character › Size: every level-2 heading grows, and the others do not.',
    },
    {
        name: 'Bell Street',
        filename: 'Bell Street.litryn',
        source: bellStreet,
        tryThis:
            'A short story set as LuaLaTeX with microtype sets it, opening paragraphs in the opening style, a quote, a scene break and a footnote. Click after “corner. ” in the first paragraph and press Enter: the paragraph splits and both halves keep the opening style; press Enter again and an empty paragraph stands at the caret. Press Backspace twice: the text is as it was, byte for byte, its space included. Click in the heading and press Enter mid-word: it splits into two headings; Backspace joins them. Press Enter at the heading’s end: a plain paragraph follows it. Where an edit cannot be made the status bar says why.',
    },
    {
        name: 'JPEG images',
        filename: 'JPEG images.litryn',
        source: jpegImages,
        assets: [
            { path: 'resources/harbour.jpg', bytes: harbour },
            { path: 'resources/harbour-grey.jpg', bytes: harbourGrey },
            { path: 'resources/harbour-cmyk.jpg', bytes: harbourCmyk },
            { path: 'resources/harbour-turned.jpg', bytes: harbourTurned },
            { path: 'resources/harbour-wide.jpg', bytes: harbourWide },
        ],
        tryThis:
            'A colour, a grey and a CMYK JPEG, placed as PNGs are, by file and SHA-256; under them a photo stored on its side, whose EXIF orientation stands it upright at 2in by 1.25in, and one in Adobe RGB with its profile. Choose the image tool, pick a JPEG of your own and click on the page: it lands upright at its natural size from its JFIF density (or EXIF or XMP resolution), its file under images/ in the project, one Undo step. Export the PDF: each JPEG is embedded as its exact file, the turned one upright, the Adobe RGB one with its profile. In Source, change a sha256 digit: the image is refused where it is named. A JPEG whose colour profile cannot be used is refused at the image.',
    },
    {
        name: 'TIFF images',
        filename: 'TIFF images.litryn',
        source: tiffImages,
        assets: [
            { path: 'resources/harbour.tif', bytes: harbourTiff },
            { path: 'resources/harbour-cmyk16.tif', bytes: harbourCmyk16 },
            { path: 'resources/star.tif', bytes: starTiff },
        ],
        tryThis:
            "An RGB TIFF, a 16-bit CMYK TIFF and a star with an alpha channel, placed as PNGs and JPEGs are, by file and SHA-256. The page shows each through the engine's own PNG of it, since browsers show no TIFF. Choose the image tool, pick a TIFF of your own and click on the page: it lands at its natural size from its resolution, its file under images/ in the project, one Undo step. Export the PDF: the CMYK harbour prints in its four inks at 16 bits, the star over the square through its alpha. Open File → Dependencies: each TIFF is listed with its pixels, resolution and colours. A TIFF holding JPEG data, or stored as a palette or bilevel image, is refused at the image with the reason and how to save it again.",
    },
    {
        name: 'PNG forms',
        filename: 'PNG forms.litryn',
        source: pngForms,
        assets: [
            { path: 'resources/river-grey.png', bytes: riverGrey },
            { path: 'resources/river-palette.png', bytes: riverPalette },
            { path: 'resources/river-16bit.png', bytes: river16 },
            { path: 'resources/river-interlaced.png', bytes: riverInterlaced },
            { path: 'resources/star-palette.png', bytes: starPalette },
            { path: 'resources/river-linear.png', bytes: riverLinear },
        ],
        tryThis:
            'A grey, a palette, a 16-bit and an interlaced PNG of the same river, and a palette star whose tRNS makes its corners clear over the blue square. Choose the image tool, pick a PNG of your own in any of these forms and click on the page: it lands at its natural size. The last river stores linear light with a gAMA of 1.0 and looks like the others, in the PDF too (CalRGB). Export the PDF: each is embedded as its 8-bit pixels. Text and other chunks that do not change the picture are read for nothing; a colour profile is carried and an EXIF orientation applied; an animated PNG, or one whose profile cannot be used, is refused at the image with its reason.',
    },
    {
        name: 'Blend modes',
        filename: 'Blend modes.litryn',
        source: blendModes,
        assets: [{ path: 'resources/river.png', bytes: river }],
        tryThis:
            'Each cell blends an orange disc into the river and a blue band in its own mode. In Pages → Layers select a disc’s group and choose another Blend: Source writes blend:, and Normal removes it; an exported PDF blends the same.',
    },
    {
        name: 'Shadows and glows',
        filename: 'Shadows and glows.litryn',
        source: shadowsAndGlows,
        assets: [
            { path: 'resources/harbour.jpg', bytes: harbour },
            { path: 'resources/star.png', bytes: star },
        ],
        tryThis:
            'In Pages → Layers select the card’s group: Shadow shows its colour, offset, blur and opacity; type 3 in Blur (mm) and the shadow softens. Select the rose spot’s group and type 6 in Feather (mm): it fades over a wider edge.',
    },
    {
        name: 'Placed SVG',
        filename: 'Placed SVG.litryn',
        source: placedSvg,
        assets: [
            { path: 'resources/compass.svg', bytes: compass },
            { path: 'resources/chart-label.svg', bytes: chartLabel },
            { path: 'resources/tide-sign.svg', bytes: tideSign },
            { path: 'resources/harbour-banner.svg', bytes: harbourBanner },
            { path: 'resources/harbour-arch.svg', bytes: harbourArch },
            { path: 'mixed-publication/fonts/Tinos-Regular.ttf', bytes: mixedRegular },
            { path: 'mixed-publication/fonts/Tinos-Italic.ttf', bytes: mixedItalic },
        ],
        tryThis:
            "A drawing in SVG placed twice, by file and SHA-256: the page shows it as the editor's own paint, exactly what the PDF prints. Select the small copy and drag a corner: it scales like any image. Export the PDF: the rose stays vector. The cartouche under the large rose is an SVG whose words are text: they are set in the document's own Tinos, regular and italic, declared with \\font, and painted as outlines. Rename the second \\font's family Tinosx: Tinos has no italic face, so the cartouche is refused at its image, with the reason; Undo. Choose the image tool, pick an SVG of your own and click on the page: it lands at its natural size, its file under images/ in the project, one Undo step. The tide board beside it writes its port's name once and sets it twice by <tref>, large and in italic. On the banner beside the small rose each letter takes its own place: HARBOUR's from a list of x values, each turned by rotate, the swell rising and falling by dy, and the pilot's line going on from run to run, its italic words a <tspan> of their own, centred as one. An SVG whose text names an undeclared family, a script, a filter or a style sheet is refused where the image names it, with the reason.",
    },
    {
        name: 'Placed PDF pages',
        filename: 'Placed PDF pages.litryn',
        source: placedPdf,
        assets: [
            { path: 'resources/leaflet.pdf', bytes: leaflet },
            { path: 'resources/leaflet-cover.pdf', bytes: leafletCover },
        ],
        tryThis:
            "Pages of a PDF placed whole, by file and SHA-256: the preview draws each page's box with its file and page, since no PDF is rendered here. Export the PDF: each page is there, its drawing and text intact. In Source change pdf-page: 2 to 1, or add pdf-box: media to the cover: its size follows the page or box. pdf-page: 3 is refused at the image: the leaflet has two pages. Choose the image tool, pick a PDF of your own and click on the page: its first page lands at its natural size, its file under images/ in the project, one Undo step.",
    },
    {
        name: 'A book in three files',
        filename: 'book.litryn',
        source: includedBook,
        libraries: [
            { path: 'chapters/one.litryn', source: bookOne },
            { path: 'chapters/two.litryn', source: bookTwo },
        ],
        tryThis:
            'The headings, the contents and the references run on across the main file and the two chapters it includes; swap the two \\include lines in Source and they follow. Choose File → Dependencies…, then Open within the book on chapters/one.litryn: the chapter opens with its own Source and Undo, the whole book its preview. Edit its heading, then choose Back to book: the book opens with the chapter’s new bytes.',
    },
    {
        name: 'Tagged publication',
        filename: 'Tagged publication.litryn',
        source: taggedPublication,
        assets: [{ path: 'resources/gradient.png', bytes: gradient }],
        tryThis:
            'Under File → Export…, press Preflight, then Download PDF: in a reader the links work, across the wrapped line too, the bookmarks list the headings and the title bar shows the title. With nothing selected, type keywords in Properties › Document › Keywords and press Enter: Source writes them in \\document, and the next PDF carries them.',
    },
    {
        name: 'Code and literal text',
        filename: 'Code and literal text.litryn',
        source: literalText,
        tryThis:
            'Select “list options” on the page and choose Insert → Code. Source shows \\verb{list options}. Undo. With a caret alone the same command asks for text. Select whole lines in Source for a \\verbatim listing.',
    },
];
