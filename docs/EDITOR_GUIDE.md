# Litryn Editor guide

## Start the editor

Open the editor in Chrome or Firefox: a served editor's address, or the private loopback URL a
local build prints when you start it from the checkout (Ctrl+C stops it):

```sh
node tools/editor.mjs --worker build-editor-local/native/litryn_editor_worker \
  --editor-assets build-editor-local/app --inspection-assets build-editor-local/inspection
```

On Windows the worker is `litryn_editor_worker.exe` from a MinGW-w64 Clang build
([DEVELOPMENT](DEVELOPMENT.md#build-profiles)), with the same app and inspection assets (the
inspection reader is WebAssembly, the same on every system). The `windows` CI lane serves the app
so and drives its sessions over HTTP; no browser runs there.

[Editor development builds](VALIDATION.md#editor-development-builds) makes that build, the
browser-owned engine that runs in the tab with no server, and `litryn compile`, which writes the
same output without the editor. Serving the editor:
[the browser app](EDITOR_APP.md#serving-the-browser-app), or
[server-owned sessions](../tools/hosting/README.md).

The editor opens on an empty page, ready to type. Text continues onto new pages as it grows, set
as it will be exported. **File → New…** starts another document, from a
[starter file](#starter-files-fit-and-extend) if you like, and **File → Examples…** opens the
bundled documents the [walkthroughs](#walkthroughs) use. [LANGUAGE](LANGUAGE.md) is the language
and [EDITOR_APP](EDITOR_APP.md) how the editor behaves.

### Session and files

A local build keeps the document until you stop it; the browser-owned engine until you close or
reload the tab, unless [local recovery](#recover-a-browser-owned-document) is on. Neither reads
back nor overwrites the file you opened.

1. **File → Open…** (Ctrl+O) opens a `.litryn` file. Its Lua does not run until you press **Trust
   and run this document**, for this document only; an example from **Examples…** opens trusted.
2. Click **Untitled.litryn** in the middle of the menu bar, type a name and press Enter (Escape
   cancels): it is the name a save suggests, and no file is renamed. Beside it stands **No file
   yet** in a new document, **No changes** in a file just opened, **Unsaved changes** once you
   change something, until you undo it, and **Saved** after a save. Only unsaved changes are asked
   about before New, Open or closing the tab.
3. **File → Save** (Ctrl+S) asks where to save, then saves there, where the browser can (Chrome);
   elsewhere it is **Download Source**. **File → Download Project** keeps the document with its
   images, fonts and libraries. Save works even when the editor's engine has stopped (end the
   `litryn_editor_worker` process to see it): the message says the file was written from this page
   and quotes anything typed on the page that did not reach the text. **Problems** keeps that text,
   with **Copy Text**, until you press **Dismiss** or open another document. If the engine was only
   slow, the text is marked not yet in the document and goes from Problems once it lands.
4. Source shows the file's bytes, and every byte you did not edit is saved as it was: comments,
   a BOM and line endings included. **File → Document Info…** names the encoding and line endings.
5. **Help → About Litryn** names the build the editor runs.

Rules: [Application and files](EDITOR_APP.md#application-and-files),
[browser-owned execution](EDITOR_APP.md#browser-owned-execution).

#### The shell

- Menu bar: File, Edit, Insert, Type, Object, Page, View, Window and Help; the document's
  name; the source pane toggle (`</>`), the workspaces and the theme. Each item shows its keys.
  A grey item, or any other grey control, says why once the pointer rests on it, and at once when
  you press it. Where the name would touch the menus or the
  workspaces (a narrow window, a long name), it takes its own row under them; a menu taller than
  the window scrolls.
- Action bar, below it: what is selected (**Text**, or an object such as **Image** · page 1)
  and its verbs: Strong, Emphasis, Underline, Strike, Superscript, Subscript, Link, Reference,
  Footnote, **Insert** (a menu), Find and **Show in Source**, which selects the selection's source.
  With text, the toolbar also has the paragraph's style, font, weight, size, colour, alignment and
  leading, the lists with **Decrease List Level** and **Increase List Level**, then **Character
  style**, tracking, capitals, the spaces round the paragraph and hyphenation; what does not fit
  the window is under **More controls** (») at the row's end. A field
  shows the value in force muted when nothing is written (Leading reads 14.4 for 12-point text).
  Clicking a panel tab, a tool or the problems light leaves the keyboard on the page.
- **Left panel**, three tabs. **Pages**: the pages two a row under their owners. A text flow (a
  `\paginate`, whose text makes its pages) has one head, **Text flow · name · N pages**, over its
  dashed pages: click the head to fold them away, right-click it for **Text Flow Settings…**,
  **Move Text Flow Earlier**/**Later**, **Decorations…** and **Add Page**. A flow's page offers
  **Go to Page** and those verbs, never Delete; a designed page stands under its own name and
  offers **Delete Page**. Each thumbnail shows the page's pictures and shapes and, over them, its
  text greeked in its own colour, headings darker, and its frames' outlines; it is drawn again once
  typing rests, never at each keystroke.
  Then icons for Add Page, Add Text Flow, Page Settings, Decorations and Delete Page.
  **Layers**: the chosen page's paint order and document layers, its icons, and each row's context
  menu. **Outline**: the headings by level, each tagged H1 to H6, the caret's heading
  highlighted, then **Tables** and **Figures** as closed groups; a row's context menu shows it in
  Source or inserts a reference to it at the caret; icons for Promote Heading and Demote Heading
  (the heading at the caret one level up or down, also in the **Type** menu), Insert Contents and
  Cross-reference; and list numbering. **Window → Pages**, **Layers** and **Outline** open the panel on that tab, or close it
  when it already shows that tab; **Write** opens Outline; the tab is remembered in this browser.
- **Page** in the middle, **Source** beside it when open; drag the splitter between them. In a
  window narrower than 900 px the open pane fills the middle, and **Show on Page**, F6 or a zoom
  closes it to show the page. A document opens with its page whole, and the page stays whole as
  Source opens beside it, the splitter moves or the window changes, until you choose a scale;
  **Fit page** or **Fit width** in the status bar makes the page follow again.
- **Properties** at the right edits what is selected (**Page**, **Text** or an object), **Find a
  property** narrows it, and the **Styles** dock stands at its foot. **Window** shows them too.
- **Status bar**: the problems light (red with errors, amber with warnings, green with none) and
  count (click for Review), the page between **Previous Page** and **Next Page** (also in the
  **View** menu; the canvas scrolls to that page's top), the caret's line and column while Source is open, a warning
  when text is unplaced or stopped, the engine's state when it needs you, **Fit page**, the zoom
  (its tooltip names Ctrl++ and Ctrl+-, which step it from anywhere in the editor) with **Fit
  width**, and whether the document is saved. In a window narrower than 1280 pixels (or
  zoomed to that) the bar is two lines high. The tool's hint and a message show only the whole
  sentences that fit, never a word cut short: press the hint or the message to read all of it in a
  small panel above the bar, which Escape or a press elsewhere closes. The bar's height stays the
  same whatever it says. Where the browser owns the
  document, the recovery item says whether copies are kept and opens their list. **File → Document Info…** shows
  the document's name, kind, encoding and line ending, problems and Undo steps.

The workspaces change the chrome, never the document: **Write** shows the page for writing,
**Design** adds the drawing tools, **Review** the Problems list, where a story that runs past its
last frame (or has none) is listed too, with **Select Frame** to choose that frame: Properties' Story
section then offers **Fit frame to text** and **Add frames for its text**. **Object**
arranges the selected object. **Page** follows the caret or the chosen object. Its commands name
the page or its text flow, as in **Move Text Flow Earlier** followed by the name `guide`. **Add Page** selects the new
page. **Add Text Flow** puts the caret in a new `\paginate` of the chosen page's size.
It leaves out any width or
height the document's own page size already gives it. Pages calls an unnamed flow **Text flow 1**,
**Text flow 2** and so on. In **Design** rulers in millimetres stand along the top and left of the
page view; **View → Rulers** turns them on or off, and each workspace keeps its own choice. The
workspace, its rulers, the theme and the declaration format are remembered in this browser.

#### Keys

| Keys | Do |
| --- | --- |
| Ctrl+Z; Ctrl+Y or Ctrl+Shift+Z | Undo; Redo |
| Ctrl+S, Ctrl+O, Ctrl+P | Save, Open, Export… |
| Ctrl+F; Ctrl+H | Find; Find and Replace, on the page or in Source, wherever the keyboard is |
| Ctrl+B, Ctrl+I, Ctrl+U; Ctrl+Shift+X or Alt+Shift+5 | Strong, Emphasis, Underline; Strike |
| Ctrl+Shift+= and Ctrl+= | Superscript and Subscript |
| Ctrl+L, Ctrl+E, Ctrl+R, Ctrl+J | Align to Start, Centre, End or Justify; the first three also place a selected figure, table, equation or object |
| Ctrl+1, Ctrl+5, Ctrl+2 | Single, 1½, double line spacing |
| Ctrl+K | Link… |
| Alt+Shift+Right; Alt+Shift+Left | The list items and headings selected one level in or out |
| Ctrl+Alt+1, 2, 3 | Heading 1, 2, 3 |
| Ctrl+Shift+N | Body Text: a heading, title or quote made ordinary paragraphs (Word's Normal) |
| Tab; Shift+Tab on the page | In a table, the next or previous cell's text selected, a new row after the last cell; in a list, the item's level deeper or shallower; elsewhere Tab writes a tab |
| Ctrl+Alt+F; Ctrl+Alt+D | Footnote; Endnote |
| Shift+Enter | Line break (`\newline`) |
| Ctrl+Enter; Ctrl+Shift+Enter | Page Break; Column Break |
| Ctrl+Backspace, Ctrl+Delete | Delete to the word's edge |
| Ctrl+Left, Ctrl+Right; Ctrl+Up, Ctrl+Down | The caret word by word; paragraph by paragraph, empty ones too |
| Ctrl+Home, Ctrl+End; PageUp, PageDown | The caret to the story's start or end; a view up or down, the view going with it, and from the story's first or last line to its start or end |
| Ctrl+` | Show or hide Source |
| F12, or Ctrl+click on the name | In Source, show where a name is declared |
| F6 | Move the keyboard between Source and the page |
| Ctrl++ and Ctrl+- (the keypad's too), Ctrl+wheel; Ctrl+0; Ctrl+Alt+0 | Zoom in and out, the page and never the interface, about the caret, else keeping the first lines shown in sight: the topmost page's top edge in sight stays where it is, its left end too when in sight (with no top edge in sight, the view's middle); fit the page; show at 100%. Where no caret is, Ctrl+= zooms in too: at a caret it is Subscript |
| Ctrl+Shift+1, 2, 3 | Write, Design, Review |
| Ctrl+D with an object selected | Duplicate a frame, shape or picture |
| Ctrl+] or Ctrl+[ with objects selected | Move forward or backward one step. Add Shift for front or back |
| Ctrl+G or Ctrl+Shift+G with objects selected | Group or ungroup |

On macOS Ctrl is ⌘, except in Ctrl+Y and Ctrl+` (Control there too) and the word keys (Option).
**File → New…** has no key, since the browser keeps Ctrl+N. In a field (Find, the name, a
property) the field keeps the text keys, and a key typed with AltGr or while an input method is
composing is never taken. Selection keys: [Selection by unit](EDITOR_APP.md#selection-by-unit).

#### Number fields

A number field takes arithmetic: `12+2` is 14, `*1.5` and `/2` scale the value it holds, and a
length in another unit (`1in`, `92mm + 3pt`) is written as typed. Arrow Up and Down step the
value (Shift: ten steps); in the focused field each notch of the mouse wheel steps it once, while
over any other field the wheel scrolls the panel. Escape puts back the value last written. A comma
is a decimal point (`10,5`). An emptied field takes the text's or object's own value away. A value
the field cannot take is refused, saying why, and the value in force is shown again. A value typed
and left by a press elsewhere is still written on what the field was showing.

1. Open **Baseline grid** and, with nothing selected, click
   **Properties › Text defaults › Baseline grid** (12).
2. Type `*2` and press Enter: the text stands double spaced, `baseline-grid: 24pt`. Undo.
3. Click the field again and turn the wheel one notch up: the grid is 13 points. Undo.

#### Look and theme

The theme button at the right of the menu bar, or **View → System Theme**, **Light Theme** and
**Dark Theme**, sets the chrome's look; System follows the desktop. The page stays paper. The
editor serves its own faces, Inter and JetBrains Mono for Source, so it looks the same offline.
The editor's address with `#kit` shows every control in each state.

### Typing, focus and empty frames

Open: **File → New…**, **Blank document**.

1. Type `Hej med dig! Hvordan går det.` with no click: a document that opens has its caret at
   its first text, as Word's has, and the keyboard with it. Open Source (Ctrl+`): the text
   stands on a line of its own inside `\paginate(text){…}`, a space typed last written `\space`
   until a word follows.
   A document this tab had open before opens where its caret last rested, reloaded too.
2. Click to the right of the text or below it: the caret goes to the nearest place in the text.
   Hold Backspace until the paragraph is empty: the caret stays in it, and one **Edit → Undo**
   brings every character back, the caret after them on the page, which keeps the keyboard.
   Ctrl+Y redoes it, the caret where the deletion left it. In Source, Ctrl+Z selects there
   instead, and the page's caret moves to the same place.
3. Double-click `Hvordan` to select the word, Ctrl+click it for the sentence, triple-click it
   for the paragraph; Ctrl+Shift+Right extends word by word, Ctrl+A selects the story's text, or
   in a note that note's alone. On a phone, tap to place the caret and hold a finger on a word to
   select it, then drag a handle.
4. While you type the caret is solid and glides; it blinks when you stop. **View → Steady
   Caret** stops the blink and **View → Animate Caret** the glide.
5. In **Design**, choose **Draw text frame** and drag on the page: the frame shows a dashed
   outline that is never exported. Click in it with **Edit text** and type. With **Select
   objects**, click the frame and immediately press Right. The frame moves one step. Undo the
   move. Press Enter on the frame (or double-click it) to type in it.
6. Choose **View → Compact Declarations** and draw another frame: Source writes it on one line,
   where **Readable Declarations** (the default) indents its options. Source you did not change is
   never reformatted.
7. Click in a paragraph, then with the mouse choose a font in the toolbar's font list, **Bold**
   in its weight list and a colour from its colour well, and type: the letters go on at the caret
   and have all three. Type `16` in the toolbar's size field and press Enter: the letters typed
   next are 16pt. Clicking **Write**, **Design**, **Review**, a panel's tab or a switch in
   Properties leaves the keyboard in the text too. Press Enter after a bold word at the end
   of a paragraph. Bold stays pressed, and what you type appears in bold. Try again, this time
   pressing an arrow key before typing. Moving the caret clears the choice.
8. Open `examples/editor-prose-100.litryn`: the pages in view show at once and the later ones
   blank until the session has been quiet a moment, when they fill in. Reopen it and at once type
   in Source near the file's end: the page holding the edit shows at once, and the blank pages
   between it and those in view fill in only when the session is quiet.
9. In the same file, narrow Source with the splitter. Each paragraph takes more rows and keeps its
   one line number. Turn off **View → Wrap Lines in Source** to scroll sideways. Switch workspaces
   and back. In Write, reopen Source with Ctrl+`. This browser remembers the wrapping choice for
   each workspace. Press Ctrl+A in Source and turn wrapping on again. The entire source stays
   selected. Click in the page text, press Ctrl+A there and change wrapping. The story stays selected.

To try Undo on a new paragraph, open **File → New…** and choose **Blank document**.
Type `One`, press Enter and type `Two` one letter at a time. Press Ctrl+Z once.
The whole word disappears and the caret returns to the empty second paragraph.
Press Ctrl+Y to restore `Two`.

To check a long run of empty paragraphs, open **File → New…** and create a blank
document. Hold Enter until the document has at least 50 pages. Hold Backspace until
the caret returns to the first line of the single empty page. Undo once to bring back
the empty paragraphs, then Redo. Type a letter and check that it appears on the first line.

Rules: [Input](EDITOR_APP.md#input), [Typing and Undo](EDITOR_APP.md#typing-and-undo),
[Pending pages](PUBLISHING.md#pending-pages),
[Undo and Redo](EDITING.md#undo-and-redo), [literal spaces](EDITING.md#literal-spaces).

### Empty, unplaced and unowned sources

1. Open an empty file, or one holding only whitespace, comments or `\document(…)`: the page says
   it has no pages and offers **New…** and **Show source**; Export has no page to write.
2. Open a file holding only `\story(quiet, through: []){Words.}`: the story has no frame, so the
   page takes no caret and the status bar says it is unplaced. Edit it in Source.
3. Open a file with text outside any `\paginate`: Problems locates it and suggests putting it in
   `\paginate{…}`. The bytes stay as written until you change them in Source.

Rules: [Readable publications](LANGUAGE.md#readable-publications).

## Walkthroughs

Each walkthrough shows one capability in a few steps: the example to open, from **File →
Examples…** unless it says otherwise, what to do, and what the page shows. Its last line links
the rules. Every example is a file under [`examples/`](../examples), which `litryn compile` sets
as the editor does.

A first document:

1. **File → New…**, **Blank document**. Type `Harbour notes`, press Enter and type a sentence.
2. Click in `Harbour notes` and press Ctrl+Alt+1: it is a heading. Select a word of the sentence
   and press Ctrl+B: it is strong. Open Source (Ctrl+`) to see `\heading{…}` and
   `\strong{…}`. Drag from `notes` into the sentence and press Ctrl+I: the selected words of both
   take `\emph{…}`, the heading's inside its braces; press Ctrl+I again to take it away.
   Click at the sentence's end, press Ctrl+B and type: the words are strong. Press Ctrl+B again and
   type on: they are plain. A size, a font or a colour chosen there goes the same way.
3. Choose **Type → Edit Style…**: its first style is **Document**. Type `12pt` in **Character ›
   Size** and press Enter: Source gains `\document(font-size: 12pt)`, and all the text grows.
4. Press Ctrl+Z: each press takes back one change, in turn, the source byte for byte.
5. **File → Export…**, **Download PDF**: the PDF holds the page as the editor shows it.

A document from a blank page, with the page and its menus alone (no Source, nothing typed but
text), as `tests/editor_blank_document_browser.mjs` writes it:

1. **File → New…**, **Blank document**: a blank page. Click it and type `Harbour
   report`; choose **Heading 1** in the toolbar's paragraph style list. Press Enter and type a
   sentence. Back in the heading, the style list shows **Heading 1**. A choice in the toolbar
   gives the keyboard back to the text, made with the keys too (Down opens a list, Enter
   chooses), and what you type at once lands after it.
2. At the end of the sentence, select the last word with Ctrl+Shift+Left and press Ctrl+B.
   Press End, then Enter, and type `Costs`. It keeps **Strong**. Press Ctrl+Alt+2 to make it
   **Heading 2**, Ctrl+Shift+N for **Body Text**, then choose **Heading 2** in the style list.
   Each change keeps the word strong.
3. Choose **Insert → Table…**. Type `2` in **Columns**, press Tab, set **Rows** to `2` and press
   Enter. The first cell's word is selected. Type `Item`, press Tab and type `Cost`, Tab, `Stone`, Tab, `40`. Right-click the cell and choose **Insert Column Right**;
   **Type → Header Row**, ticked, turns the header row off, and on again; **Type → Delete Column**
   takes the column away. Tab in the last cell adds a row.
4. Click below the table: the caret stands in the empty paragraph after it. Type a line and choose
   **Insert → List**; press Enter, type an item and press Tab: it goes a level deeper, and
   Shift+Tab brings it back. In plain text Tab writes a tab.
5. Choose the **Rectangle** tool and drag beside the last line: the rectangle is written into the
   text and selected. In Properties set **Wrap** to **Around its box**: the words go round it.
6. Click in the text: the caret is back. Press Ctrl+End and Enter, then **Insert → Contents**: the
   contents takes the empty paragraph's place.
7. Click Undo until the page is blank again, then Redo until it is all back.

Design from a blank page, as `tests/editor_design_blank_browser.mjs` does it:

1. **File → New…**, **Blank document**, then **View → Design**. Click the page, then choose **Page →
   Page Settings**: Properties shows the page. Type `1.25in` in the left margin and press Enter:
   the text moves in and Properties stays on the page for the next field.
2. The page's **Decorations** says there is no artwork yet and what one is; **Header** puts the caret
   in the page's top margin: type `Report` and it is the running header. Undo.
3. In **Pages** press **Add Page**. On the new page draw two rectangles with the **Rectangle** tool
   and choose **Select**. Click one, then
   Shift+click the other (Ctrl+click works too): both are chosen, on the page and in **Layers**.
   Press Ctrl+G: one group holds them, and it is what is now selected.
4. In Layers, right-click the group's row: **Rename…** is off, as a group has no id to change.
   Choose **Move By…**: its ΔX and ΔY fields open under the list, ready to type; Escape closes
   them. Press the row's eye: its **hidden** badge sits on a line
   under the name, with Hide and Lock still beside it. Show it again and Undo.

### Writing

#### Formatting and spacing

Open **Formatting**.

1. Select a word, on the page or in Source, and press **Strike** (Ctrl+Shift+X): Source writes
   `\strike{…}` and a line runs through the word, one on each line a wrapped phrase reaches.
   Press it again, or Undo, to take it away.
2. Select a word and press **Underline** (Ctrl+U): Source writes `\underline{…}`, drawn from the
   face's underline and broken round descenders. Strong (Ctrl+B) and Emphasis (Ctrl+I) combine
   with either.
3. Select a word on the page, click **Size** in the toolbar and press ↑ three times: Source writes
   one `\format(font-size: …){…}` round it and changes its number. Choose a colour: it joins the
   size in the same braces. Drag over the word before as well: **Size** and the colour read
   **Mixed**, and what you set there both words take. Undo to the first step. Select the word,
   empty **Size** and press Enter: only its colour stays, `\color(…){…}`.
4. Click between two words, with nothing selected. Type `20` in **Size** and press Enter, choose a
   colour and press Ctrl+B: the toolbar shows all three, its tooltips say **for what you type
   next**, and Source is as it was. Type a word: it stands in
   `\strong{\format(font-size: 20pt, color: …){…}}`, one Undo step. Press Ctrl+I, then Enter, and
   type: what you chose goes along, and the new words are emphasised. Choose another size and press
   ←, or Escape: the toolbar shows the text's own again and nothing is written.
5. In Source change the numbers in `\color(r: 160, g: 40, b: 20)`, or write the colour as six
   digits, `\color(#a02814)`: the phrase takes the new colour.
6. Type words before `\nobreak{10 mm}` until it reaches the line's end: it moves to the next line
   whole. `6\nobreak{ }p.m.` is a space that never breaks. `\nobreak{and/or}` never breaks after
   its slash; the breaks either side of its braces are the surrounding text's.
7. In `12\space(thin)500`, change `thin` to `em`, `en`, `hair` or `digit` for another fixed
   width; `wide` is a problem that names the kinds there are.
8. Select `10 mm` on the page and press Delete: `\nobreak{…}` goes with its text, one Undo step.
   Undo. In Source write `\emph{}` after `metres`: Problems warns that it formats nothing (4600).
   Choose **Remove** in its row: it goes, one Undo step.
9. Select `emphasis` on the page and press Delete: `\emph{…}` goes with it, and the space
   before it. Press Ctrl+Z, select it again, press Ctrl+X, then Ctrl+V: it stands as it did. Undo
   both. Delete it again and type `stress` at once: the caret kept its style, so Source writes
   `\emph{stress}` right after the comma, whose space went with the word, one Undo step. Undo twice.
   Delete it again, press → then ←, and type: a moved caret drops the style and the word is plain.
10. Drag from `Spacing is written too` into the last paragraph and choose **Insert → List**: the
   two paragraphs become one `\list{…}`, each an `\item{…}` on its own line, their formatting
   and spaces byte for byte; one Undo step takes it back. **Insert → Quote** writes one
   `\quote{…}` round both, the blank line between kept, and chosen again takes it away. A heading
   or a quote asked for in a list item is written inside it, `\item{\heading{…}}`, and in a table
   cell so is a list.

Rules: [formatting](LANGUAGE.md#emph-strong-strike-underline-color-format),
[spaces](LANGUAGE.md#space-newline-tab-nobreak-blankline-break),
[Format](EDITOR_APP.md#gestures-and-commitment).

#### Settings before any text

Open: **File → New…**, **Blank document**.

1. Set **Size** in the toolbar to 18, press Enter and type `Big words`: they are 18 points. Undo
   takes the words back, then the size.
2. Type `One`, press Enter and choose **Heading 2** in the paragraph style list, then type `Two`: a
   heading. Undo twice. Any other setting of the toolbar works likewise on the empty line, before
   its first word: font, weight, colour, alignment, spaces, tracking, capitals, a list.
3. Set **Size** to 18 on the empty line and press ↑ without typing: the line is plain again. A
   setting made where nothing is typed goes when the caret leaves, and its Undo step with it.
4. Press ↓, type `Two` and enter `10,5` in **Size**: 10.5 points. Enter `0`: the notice says why
   not, and the field shows 10.5 again. Empty the field and press Enter: the paragraph has the
   document's size.
5. Choose **Ellipse** in the tools and draw one on the page. Click in the text beside it and type
   at once: the words go in the text. Set **Size** with the caret in them, or after Ctrl+A.

Rules: [settings before any text](EDITING.md#settings-before-any-text),
[drawing on a text's page](EDITOR_APP.md#drawing-on-a-paginates-page).

#### Headings

Open **Headings**.

1. Click in a plain paragraph and choose **Insert → Heading 2** (Ctrl+Alt+2): the paragraph
   becomes a level-2 heading, one Undo step, its `\emph{…}` kept. With the caret in a heading,
   another level changes it. Undo, then drag from `A native heading` into `Source editing` and
   press Ctrl+Alt+3: all three paragraphs are level-3 headings, the heading among them changing
   only its level, one Undo step. In Source the same works from a caret, a selection or a
   heading's header line, and on an empty line it writes an empty heading, the caret in it.
   The caret stays after the same words, so typing goes on. The toolbar's paragraph style list
   offers **Body Text**, **Heading 1** to **Heading 3** and **Quote** above the document's styles,
   as a word processor's does; **Body Text** (Ctrl+Shift+N) makes every heading selected an
   ordinary paragraph again, and takes text out of its quote. Undo.
2. Choose **Type → Edit Style…** and pick **for \heading(level: 2)**. Type `20pt` in
   **Character › Size** and press Enter: every level-2 heading grows, and the others do not.
3. Click in **Recoverable writing**, right-click **aside** in the Styles dock and choose **Apply to
   Element**. The heading gains `style: aside` and turns grey like the last heading.
   Right-click **No style** and choose **Remove Element Style** to take it away.
4. Click in **Exact source** and open **Properties**: type `roman` in **Numbering** and press
   Enter. Source writes `numbering: roman` in the level-2 style, and each level-2 heading shows
   its number. Type `none`, what headings take already, and the option goes again rather than
   being written. **Start here at** `5` starts this heading's count at 5.
5. In Source write `\style(for: \heading(level: 7), font-size: 9pt)`: Problems says a level is
   1 to 6.

Rules: [\heading](LANGUAGE.md#heading),
[numbering](LANGUAGE.md#numbering-logical-order-and-the-outline).

#### Enter and Backspace

Open **Bell Street**.

1. Click after `corner. ` in the first paragraph and press Enter: the paragraph splits there and
   both halves keep the `opening` style. Open Source: the space stays where it was written, at the
   end of the first half. Press Backspace: the text is as it was, byte for byte.
2. Click before `Yet` instead and press Enter twice: the second Enter leaves an empty paragraph
   at the caret. Press Backspace twice, or Ctrl+Z twice: the source is as it was.
3. Click in the middle of `Bell` in the heading and press Enter: it splits into two headings, the
   second written with the first's level and style. Press Backspace: they join again. Press Enter
   at the heading's end: a plain paragraph follows it, in the body's style.
4. Click at the start of the quote's text (`Do not throw…`) and press Backspace: it joins the
   paragraph before, whose style it takes, as Word does. Press Ctrl+Z, then press Enter at the
   quote's end: an empty paragraph follows inside the quote, in its style. Where an edit cannot be
   made, the status bar says why and nothing changes.
5. Select all of the heading's text and press Delete: the caret stays on the heading's empty line,
   as tall as it was, and Source shows `\heading{}`. Type a letter: nothing around it moves.
   Delete it and press Enter: an empty paragraph follows the empty heading. Press Ctrl+Z, then
   Delete: the heading goes, and the caret stands at the start of the text after it.
6. Press Ctrl+Z until the heading's text is back, select all of it and press Enter: the text goes,
   the heading stays, empty, with its level and style, and a plain empty paragraph after it takes
   the caret, as Enter at the heading's end gives. One Ctrl+Z brings the text back.

If Backspace would bring the next paragraph up against an unfinished backslash escape,
the paragraphs stay apart. In Source, remove the stray backslash or double it to show one.

Rules: [Enter](EDITING.md#enter), [empty blocks](EDITING.md#empty-paragraphs-and-blocks),
[joins](EDITING.md#joins), [refusals](EDITING.md#planners-and-admission).

#### Selections across headings, blocks and cells

Open **Balanced columns**.

1. Drag from the middle of the heading `The fish market` into the first line of the paragraph
   after it and press Delete: one heading holds the heading's start and the rest of the paragraph,
   and Source shows the heading's closing brace moved after the joined text. Press Ctrl+Z: the
   bytes come back in one step. Backspace, typing a letter, Cut and Paste over the same selection
   join the same way.
2. Make the same selection and press Enter: the selected text goes, the heading keeps its start
   and the paragraph keeps its rest.
3. Open **Tables** and drag in Table 1 from `06:12` into `High water` and press Delete: the text
   of the cells the selection reaches goes and the table stays. Undo, select again and type: the
   text goes into the first cell.
4. Open **Counters**, click in the caption `Depths at the weir.` after `Depths ` and press Enter:
   the figure ends there and `at the weir.` follows it as a paragraph. Undo and press Shift+Enter
   instead: the caption keeps one paragraph, `\newline` breaking its line. Undo, select all of the
   caption and press Enter: its text goes and an empty paragraph after the figure takes the caret.
5. Open **Text in a frame**, click in the headline and Shift+click in the article: the selection
   stays in the headline, reaching its end toward the article, as a selection never spans two
   stories, and nothing is refused.
6. Open **Anchored objects** and drag from the end of the paragraph before the tide table into
   `High water`, then press Delete: the paragraph loses its end, the cell loses `H`, and no
   paragraph joins the table. Undo.
7. Open **Code and literal text**, drag from inside the heading into `Run` on the next line and press
   Delete: the heading takes the rest of the paragraph, Source writing it `\heading{…}` instead
   of the literal group so it can hold `\verb`. Undo, then drag from `en` in the listing's last
   line into the next paragraph and press Delete: its text joins the listing's last line as
   plain characters. Undo, then select from after `en` in `end` to just before `group` in
   `A level-one group`. Paste two lines of plain text, `}` on the first and `my ` on
   the second. The listing ends with `en}` and `my group can hold double brackets: t[i[j]]`
   followed by the period. In Source, check the matching `[=[` and `]=]` and the indentation
   on the new line. Undo restores both paragraphs.
8. Open **Copying and pasting**. Select `hour later each` and type `hour earlier every`.
   The new words are bold, like the start of the selection. In Source, check that the phrase
   reads `\strong{an hour earlier every} day`.

Rules: [the general edit](EDITING.md#the-general-edit),
[clearing cells](EDITING.md#clearing-cells), [ranges across targets](EDITING.md#ranges-across-targets).

#### Copying and pasting

Open **Copying and pasting**.

1. Drag over `an hour later` and press Ctrl+C, click after `Paste here.` and press Ctrl+V: the words
   are bold, Source writing `Paste here.\strong{an hour later}`. Press Ctrl+V again: they go in the
   same `\strong{…}`. Press Ctrl+Z twice, once for each paste, then Ctrl+Shift+V: the words alone.
   Undo.
2. Click before the formula, press Shift+→ and Ctrl+C, then click after `Notes` and press Ctrl+V: the
   heading holds the formula. Undo. Copy the star in the same way and paste it after `High water` in
   the caption. Undo.
3. Drag from `table.` in the first item to the end of the second, copy and paste after
   `Paste here.` A numbered list of the two items follows the paragraph. The id `summer`
   stays with the original item. Undo and paste after `07:04` in the table. The two items
   occupy two lines in the same cell. The second starts with `2.` and `an hour` stays in
   italics. Undo and paste after `Notes`. The two lines share one heading. Undo.
4. Press Ctrl+X over the second item, from the end of the first, press Enter after `Paste here.` and
   paste: the item keeps its id, which nothing else has now.
5. Copy the star, choose File → New and paste: nothing is written, and the notice says that the new
   document has no file named `resources/star.png`. Copy the bold words instead and they paste bold.
6. Paste any of them in another program: it gets the text.
7. Copy a few paragraphs from a web page or an email and paste them after `Paste here.`
   Check that each paragraph stands on its own and that one Undo removes them all. Paste
   the same text into a table cell. Each paragraph now occupies a line in the cell.
8. In a word processor write a line, press Shift+Enter, write another, press Enter and write a
   third. Copy all three and paste them after `Paste here.` The first two lines share a
   paragraph and the third starts a new one.
9. Paste a long article after `Paste here.` in one go. Check the last paragraph on the new
   last page. Type a letter there. Undo once to remove the letter and again to remove the article.
10. Copy two paragraphs. Hold Ctrl+V after `Paste here.` and let go. Give the last page
    time to catch up. Type a letter and press Ctrl+Z twice. The letter and then one copy
    disappear. Scroll back and click in the text on an earlier page. A grey page fills in
    before it places the caret. Redo the paste and check that exactly one copy returns.
11. Copy a single sentence. Paste it several times in one paragraph, then copy a different
    sentence and repeat. Undo one paste at a time through the change of sentence. Type at
    the restored caret and check where the new letter lands.

Rules: [copied source](EDITING.md#copied-source), [pasted text](EDITING.md#pasted-text).

#### Lists, links, references and figures

Open **Technical article**.

1. Click in a list item. Its **List** or **Numbered List** button looks pressed, and **Insert**
   ticks the same choice. Type a word. It goes into the item. Its marker or number takes no caret.
   Under **Using**, click after `report as` and type. The letters stand before the list.
2. In Source select two plain lines and choose **Insert → List** (or **Numbered List**): each
   line is an item. Select a word and press Ctrl+K, then type a target in the **Link** dialog and
   press Enter: the word is a link, and so are the words of every paragraph selected. In a link
   Ctrl+K shows its target to change it; at another caret Link writes the address as its text.
   In a list, click in the second item and press **Increase List Level** on the toolbar
   (Alt+Shift+Right): it moves under the first item, one level in; **Decrease List Level**
   (Alt+Shift+Left) brings it back. In a heading the same keys make it a level lower or higher. Undo.
3. Put the caret in text and choose **Insert → Reference…**. Type `usage`, choose **Its title**
   under **Shows** and press Enter: `\ref(usage, show: title)` reads **Using**. In Source change
   the heading's id `usage` to `use`: the references show `?`, Problems locates them and Export
   refuses. Undo. A heading's row in the **Outline** does the same from its context menu:
   right-click **Using** and choose **Insert Reference at the Caret**. Type after the reference.
   In **Callouts**, place the caret in the first paragraph. Choose **Insert → Reference…**,
   select **Harbour notes**, choose **Its title** and press Enter. In Source, the heading
   has gained the id `harbour-notes` and the paragraph has a reference to it. One Undo
   removes both changes. In **Generated report**, put the caret in the last paragraph and
   search for `heading quay` in **Insert → Reference…**. Choose **Its title**. This inserts a
   reference to **On the quay** using the id `sec-quay` that the command gave the heading.
   The `\section` call in Source stays as it was.
4. Click **Installing** in the left panel's **Outline** tab: its source is revealed, and
   **Properties** offers **Numbering of level 2 headings**. Choose **i, ii, iii** and press
   **Apply numbering**: Source declares `\style(for: \heading(level: 2), numbering: roman)`, and
   the heading and every `\ref` to it read 1.i.
5. With **Installing** still chosen, press **Demote Heading**, the second icon under the Outline:
   Source writes `\heading(install, level: 3)` and the Outline indents it a step. **Promote
   Heading**, the first, takes it up again, and once more to level 1, written without `level:`;
   at level 1 Promote is off, at level 6 Demote. Undo.
6. With the caret in a heading, change its id in **Properties** and press **Rename id**: the
   heading and every reference to it change, one Undo step.
7. In **Design**, place a PNG with **Place PNG image**, click in a paragraph and choose **Insert →
   Figure**: a `\figure` with the picture and `\caption{Caption}`, each on a line of its own two
   spaces deeper, follows the paragraph, the caption selected to type over. Type above it: the
   figure moves with the text, while a placed image stays on its page.
8. The article opens with `\contents(depth: 2)`. Change it to `depth: 1`: the contents lists only
   level 1. **Insert Contents**, the third icon under the Outline, writes one after the caret's
   paragraph, or in an empty one's place; **Insert → List of Tables** and **List of Figures** write
   those lists.

To draft a figure before adding a picture, open **File → Examples → Figure drafts** and expand
**Figures** in **Outline**. Figures 1 and 2 say **No picture**. Edit Figure 2’s caption directly on
the page. Click in “We marked the route” and choose **Insert → Figure…**. Choose a PNG such as
`examples/resources/gradient.png`. The new first figure shows the picture and **Caption**,
selected to type over. Undo. Copy the `\rectangle(…)` from Figure 3 into the empty braces of `\figure(route){}`.
Figure 1’s warning clears and the references keep their numbers. Undo and export a PDF. Figure 1
leaves no picture box, and Figure 2 prints its caption.

Rules: [\list](LANGUAGE.md#list-item), [\link, \ref](LANGUAGE.md#link-ref),
[\figure](LANGUAGE.md#figure-caption), [\contents](LANGUAGE.md#contents),
[blocks inside a paragraph](LANGUAGE.md#blocks-inside-a-paragraph).

#### Code and literal text

Open **Code and literal text**.

1. `\verb{a  b   c}` shows inline text exactly, its spaces included; the listing,
   `\verbatim{…}`, keeps its indentation, line breaks and blank lines, and its `--` line is text,
   not a comment.
2. On the page select **list options** and choose **Insert → Code**. In Source notice
   `\verb{list options}`. Undo, put the caret beside the words and choose **Code** again.
   Enter `x}` and choose **Insert**. Source now has `\verb[[x}]]` at the caret. Undo.
   The command uses the selected words on the page. In Source it keeps every selected byte,
   including formatting commands. Select whole lines in Source for a `\verbatim` listing.
   Now select just `help` inside `\verb{tool --help}` in Source and choose **Code**.
   The editor refuses the command and leaves the listing and the inline code unchanged.
3. In Source select the listing's lines and press Tab: they move right in Source, and the page
   does not change. Undo.
4. On the page click at the end of a line of the listing, press Enter and type `if {`: the new line
   is indented as the listing is, and Source now has its body as a literal group, `[[…]]`, since
   the brace has no partner. Undo.
5. On the page click after `tool` in the first line's code and press Enter: the paragraph parts
   there, both halves of the code still code. Undo.
   At the same place type `{` instead. Source now reads `\verb[[tool{ --help]]`. Type `]]` after
   the brace. Source uses `[=[…]=]` to keep both brackets in the text. Undo the typing.
6. Source writes the heading as `\heading[[Literal text]]`. On the page type ` {a}` at its end: the
   same Undo step writes it in braces, `\heading{Literal text \{a\}}`. Undo.
7. On the page select from the paragraph before the listing to the one after it and press
   **Ctrl+B**: all of it is bold, the listing by its own option, `\verbatim(font-weight: 700)`.
   Press **Ctrl+B** again: Source is as it was. **Insert → List** makes the listing an item too.

Rules: [\verb, \verbatim](LANGUAGE.md#literal-text).

#### Where a command ends

Open **Command attachment** and compare the source with the page.

1. Find `\strong {bold}` and the line break after `\format(font-size: 14pt)`. Both bodies keep
   their formatting. The space and line break before the braces produce no text.
2. In Source put the opening brace of `\strong{bold again}` on the next line and indent it.
   The page stays the same. Add a blank line there. Problems now reports the missing input
   and the separate group. Undo and check that the bold text returns.

Rules: [Syntax in one screen](LANGUAGE.md#2-syntax-in-one-screen).

#### Suggestions in Source

Open `examples/declared-commands.litryn` with **File → Open…**. It is not trusted, so none of its
Lua runs, and the suggestions need none.

1. In Source, on a new line of the text, type `\`: the commands that can stand there are listed,
   the document's own `marked` and `note` first. Type `fo`: `format` and `footnote` are left, the
   first chosen, with what it does under the list. Arrow Down chooses the next; Enter or Tab writes
   the one chosen. Take `format`.
2. Type `(`: the options `\format` takes are listed. Type `col` and press Tab: `color: ` is
   written, and the colours it may be follow, `rust` among them. Type `r`, take `rust`, then
   `){Red}`.
3. Type `\note(`: its choices and inputs are listed, and after `kind: ` the choices alone. Press
   Escape: the list closes, and Enter is a new line again, even if a list was still on its way.
   Undo what you wrote.
4. Put the caret in a word such as `size` in `\note(warn, size: 14pt)` and press Ctrl+Space: the
   list opens at that word, and what you take replaces the whole word.
5. Rest the pointer on `\paginate`, on `margin` or on `rust`: a note says what it is.
6. Put the caret in `rust` in `color: rust` and press F12, or hold Ctrl and click the word: `rust` is
   selected in the `\let` that gives it its colour. `\note` leads to its `\command` in the same way,
   and **Edit → Show Declaration** does what F12 does.

Rules: [Source completion](EDITOR_APP.md#source-completion). The same in a code editor:
[Your own code editor](#your-own-code-editor).

#### Declared commands

Open `examples/declared-commands.litryn` with **File → Open…**: it is not trusted, so no Lua runs.

1. The page shows each call as needing trust, and the margin, `\inset(2)`, as an inch with
   warning 4010. Press **Trust and run this document**: the notes are set and the margin is 18mm.
2. Change `\let(fine: 9pt)` to `12pt`: the third note's label and text follow. Change
   `\inset(2)` to `\inset(4)`: the margin widens to 24mm.
3. Change `size: 11pt` in the `note` signature to `size: length`: the first note is refused where
   it is called, since the size is now required. Undo.
4. Change `\swatch(true)` to `\swatch(false)`: its square turns blue, as the other is.

**Exact decimals** shows a Lua number meeting the page: it paints exactly what the same sizes
written in source paint.

Rules: [\command](LANGUAGE.md#command), [Scripting](SCRIPTING.md).

#### Insert from the page

Open **Technical article**.

1. Click at the end of a paragraph on the page, type a word and choose **Insert → Table…**.
   Set **Columns** and **Rows** to `2`. Press Enter. The table follows the paragraph, the word
   is kept and the table's first word is selected. Undo twice.
2. **Footnote** (Ctrl+Alt+F) puts its mark at the caret, the caret in its text; **List** makes the
   caret's paragraph an item; **Equation…** asks for a formula and puts it after the paragraph.
   Select a rectangle instead: each **Insert** entry is disabled, its tooltip saying why.
3. With the caret on the page, press Ctrl+F and type `bullet`: both bullets are highlighted and
   counted; Enter selects the next. `verb` finds nothing on the page, since each one in Source is a
   command's or a style's name. A match of one letter of a ligature (`f` in the "fi" of EB Garamond)
   highlights that letter alone; the caret, a key and a format take a ligature's letters one by one
   too. The count covers the whole document and stays the same as Enter moves through it: a match on
   a page not laid out yet is laid out when Enter reaches it, and one in overset text is selected in
   Source, the count reading "in overset text".
4. Press Ctrl+H: **Replace** writes the selected match, **Replace all** every match counted, each
   one Undo step. Escape closes the bar.

Rules: [Find](EDITOR_APP.md#find), [Commands at the caret](EDITOR_APP.md#commands-at-the-caret).

#### Scripts

Open **Scripts**: its two paragraphs say the same thing, in Source Serif and in Tinos, with
`m^{3}`, `H_{2}O`, `2^{nd}`, `CO_{2}` and `x_{n+1}` written as scripts.

1. In the Source Serif paragraph the 3, the 2s and the nd are the face's own superior and inferior
   figures; in the Tinos one every script is made smaller and raised or lowered. The lines keep
   their spacing.
2. Click just after the 2 of H₂O and type 4: Source shows `H_{24}O`. Backspace removes it.
3. Select the 2 of CO₂ and choose **Type → Subscript** (Ctrl+=): Source writes `CO2`. Choose it
   again: `CO_{2}`. **Type → Superscript** takes the subscript's place: `CO^{2}`. Undo.
4. Select May and choose **Type → Superscript** (Ctrl+Shift+=): Source writes `^{May}`. Undo.

5. Click in the first paragraph. Choose **Type → 1.5 Line Spacing** (Ctrl+5). Source shows
   `leading:1.8em`. Undo and try Ctrl+2 for double (`2.4em`) and Ctrl+1 for single (`1.2em`).
   Each follows the size of the type. Undo each change to restore the previous spacing.
   If your browser takes a shortcut, use the same command in **Type**.
6. Select one word in the middle of the first paragraph and set its size to 30 in the toolbar: its
   line opens to hold it, and the lines above and below keep their spacing. Undo.

Rules: [Scripts in prose](LANGUAGE.md#scripts-in-prose).

#### Maths

Open **Maths**: inline maths is written `\( … \)` and displayed maths `\equation(id){…}`, in
LaTeX's spellings, set in STIX Two Math.

1. Each equation is centred with its number at the right, as `\style(for: \equation, numbering:
   arabic)` asks; `\ref(gauss)` reads (2).
2. Click just after the hypotenuse's `\sqrt{a^2 + b^2}` and press Backspace: the whole maths goes in
   one step. Undo. The notation itself is edited in Source.
3. In Source change `\frac{n(n+1)}{2}` to `\frac{n^2+n}{2}`: the page follows. Write `\sqr` for
   `\sqrt`: Problems locates it, and the maths stands in as its bytes. Click the mark and choose
   **Use \sqrt**: the maths is set again.
4. Click in a paragraph and choose **Insert → Equation…**. Type `\frac{a` and press Enter: the
   dialog keeps it and says that something in it is left open. Finish it, `\frac{a}{b}`, and press
   Enter: the equation follows the paragraph, the caret behind it. In a sentence, **Insert → Inline
   Maths…** puts a formula at the caret; with `x^2` selected there, that is the one it offers. Undo
   both.
5. Click just before “whenever” below the first equation. Press Backspace once. The equation
   is selected and Source stays unchanged. Press Delete to remove it, then Undo to restore it.
6. Export a PDF and copy the hypotenuse's maths from it: it pastes as `c = \sqrt{a^2 + b^2}`.
6. On the first page open **Layers** and choose **Contents** under **In text**. Press Delete.
   The list goes and the headings stay. Undo restores the list.

Rules: [\equation](LANGUAGE.md#maths).

#### Tables

Open **Tables**. A `\table` holds `\row`s, a row's cells separated by `|`.

1. Table 1 has a heavy rule above its header, a hairline under it and no vertical rules; its
   columns are `18mm, 1fr, 2fr`. In Source change `2fr` to `1fr`: the last two columns are equally
   wide and their text breaks again. Undo. Its heights keep to the right: `column-align` has a word
   for each column. Change `[start, end, start]` to `center` alone: every column is centred. Undo.
2. Click in “High water at the outer wall” and type: the cell grows a line when it needs one,
   and its row with it. A `|` you type is written `\|`, text, not a new cell. Enter writes a line
   break in the cell.
3. Click in “06:12”, press Shift+Right into “2.4 m” and choose **Type → Merge Table Cells**:
   Source writes one `\cell(span: 2){…}` across both columns. Undo.
   Ctrl+Right goes on by words from cell to cell, standing at each cell's end and the next one's
   start; Ctrl+Left goes back the same way.
4. Put the Source caret on an empty line and choose **Insert → Table…**. Set **Columns** to
   `2` and leave **Rows** at `3`. Press Enter to insert a header and two rows of words to type
   over. The first word is selected on the page. Type `Item`,
   press Tab and type `Cost`, Tab again to the next row's first cell, and Tab in the last cell
   adds a row. Right-click a cell: **Insert Column Right** adds an empty column, **Header Row**
   turns the header row off, **Turn Table Cell › To the Left (90°)** stands its word on its side,
   and **Delete Table** takes the table away, each one Undo step. With text of two rows selected,
   **Delete Row** takes both.
5. Table 7, the day's log, breaks between rows into the next column and page, its header row
   painted again at the top of each part. Change its `Time` to `Hour` in Source: every repetition
   follows. Undo. In Source select the rows from `08:30` to `21:30` and delete them: the log now
   fits in a column, so it opens the second one whole. Click in its “Slack water” and choose
   **Type → Keep Table Together**, which was ticked: Source writes `keep-together: false`, and the
   log begins below the text again and breaks. Undo three times, so that the log is whole again.
6. In Table 5, click in “Inner basin” and choose **Type → Turn Table Cell → Upright**: the heading
   stands upright. Undo. Click between the letters of “North pier”, then “Inner basin”.
   In both directions the caret lies across the text. Type a letter, check that it appears
   where the caret stood and Undo.
7. Click in “High water at the outer wall” and choose **Center** for **Properties › Paragraph ›
   Alignment**: Source writes `\cell(align: center){…}`, the cell's own option.
8. Click after `outer wall.` in Table 1's caption, below its rows, and press Enter: an empty
   paragraph follows the table, as after a figure. Undo. In Table 2's caption, `Boats at the
   quay.`, above its rows, press Enter: nothing changes, and the status bar says why: no paragraph
   can stand between a caption and its table. Shift+Enter breaks the caption's line.
9. In Source change Table 4's `space-before: 10pt` to `0pt`: the table moves up to the text above
   it. Write `space-after: 30pt` after it: the text below the caption moves down. Undo both.

Rules: [\table, \row, \cell](LANGUAGE.md#tables), [cells](EDITING.md#containers-and-cells).

#### Footnotes

Open **Footnotes**: each `\footnote{…}` is written where its mark belongs, and its text is set at
the foot of the page holding the mark, under a short rule.

To try a break at the start of the story, remove `\heading{The tide mill}` in Source.
Click before “The mill”, press Enter, then type `X`. A blank paragraph precedes “XThe mill”
and the first note stays with “centuries”. Undo the typing and the break.

1. Click in note 2 at the first page's foot and type `X`: Source writes it inside that
   `\footnote{…}`. Backspace removes it. Note 3, too long for the first page's foot, goes on at
   the second's.
2. Press Ctrl+A in note 2 and type `X`: that note's text alone is replaced. Undo. Drag from the
   text down over the notes: the selection stays in the text.
3. Click just after a mark and press Backspace: the note goes whole, one Undo step. Undo.
4. Put the Source caret after “corn” and choose **Insert → Footnote** (Ctrl+Alt+F): an empty note
   1 is at the foot and the others renumber. Type its text there. Undo.
5. In the `for: \footnote` style write `numbering: symbols`: the marks read *, †, ‡ and §. In the
   paginate's `footnote-rule:` write `length: column`: the rule runs the column's width. Undo both.

Rules: [Notes](LANGUAGE.md#notes).

#### Endnotes

Open **Endnotes**: each `\endnote{…}` is written where its mark belongs, and `\endnotes` under the
Notes heading sets them.

1. Click in the second note under Notes and type `X`: Source writes it inside that `\endnote{…}`,
   in the paragraph above. Backspace removes it.
2. Put the Source caret after “corn” and choose **Insert → Endnote** (Ctrl+Alt+D): an empty note 1
   stands under Notes and the others renumber. Undo. In a document without endnotes the same command
   also writes `\endnotes`, at the end of the text, so that the note is set there.
3. In the `for: \endnote` style write `numbering: "[{n}]"`: the marks and the notes read [1], [2]
   and [3]. Undo.
4. On the page where the notes begin, open **Layers**, choose **Endnotes** under **In text**
   and press Delete. The first note is a problem because nothing collects it. Its text is still
   in Source. Undo restores the list. You can also put the Source caret on an empty line after
   the notes' marks and choose **Insert → Endnotes** to collect them there.

Rules: [Notes](LANGUAGE.md#notes).

#### Page references

Open **Page references**: `\ref(weir, show: page)` is the number of the page the heading `weir` is
set on.

1. Page 1 says where the weir, the ford and the estuary are, and the contents lists each chapter
   with its page after a dotted leader.
2. In Source copy the weir section's last paragraph and paste it twice after it: the section runs
   onto another page, and every reference, contents entry and `\page-count` after it follows. Undo.
3. At the end of “by the sea wall.” type ` The ford is on page `, choose **Insert → Page
   Reference…**, type `ford` and press Enter: Source writes `\ref(ford, show: page)` and the page
   reads 3.
4. Click a page of the guide in **Pages** and choose **i, ii, iii** for **Properties › Page ›
   Numbering**: every page reference reads ii, iii, iv. Undo.

Rules: [\link, \ref](LANGUAGE.md#link-ref),
[\page-number, \page-count](LANGUAGE.md#page-number-page-count).

#### Counters

Open **Counters**.

1. Figures read `Figure 1.1`, restarting at each chapter (`reset-at: \heading(level: 1)`);
   plates, `\figure(kind: plate)`, count apart as `Plate I`, `Plate II`. The two lists at the top
   are `\contents(\figure(kind: plate))` and `\contents(\figure)`.
2. Click in the item **Compare it with last week's.**: **Properties** shows **List**. Type `roman`
   in **Numbering** and press Enter: Source writes `numbering: roman` in the `\list` header and
   the items read i., ii., iii.
3. Type `4` in **Marker gap** and press Enter: the numbers stand 4 points from the items' text.
4. Put the Source caret in the quay figure's header, right-click **No style** in the Styles dock
   and choose **Remove Element Style**. `Chart 2.1` changes to `Figure 2.1`.
   Undo.
5. In Source write `reset-at: page` in the level-2 heading style: Problems locates it (3171),
   since a count does not restart at pages.
6. "Chapter 1" and "Figure 1.1" are bold and dark red while the heading's title and the caption
   keep their own style, since the chapters' and the figures' `for:` styles say `label-style:
   label`. Click in a level-2 heading's title, type `label` in the Numbering section's **Label
   style** and press Enter: the level-2 style gains `label-style: label` and "1.1" turns dark red
   too, one Undo step.
7. Each chapter's title stands at a tab stop after "Chapter 1", since its format ends in `{tab}`.
   Click in **The river** and type `{{{n}}}` in **Numbering**: the chapters read {1} and {2}.
   Undo. In Source change `{tab}` to `{tab`: Problems locates `{tab` itself (3600) and the
   chapters show no label, a heading's default. Undo.
8. Captions read "Figure 1.1: Depths at the weir." since the captions' style says
   `label-separator: ": "`. Click in a caption: the Numbering section shows **Label separator**
   `: ` beside **Numbering**. Type ` — ` and press Enter: the style's value changes and every
   caption reads "Figure 1.1 — …", while the lists at the top keep "Figure 1.1" alone. Undo. In
   Source write `label-separator: 3` on one `\caption`: Problems locates the `3` (3603) and that
   caption reads "Figure 1.1. …", the default. Undo.
9. Each caption is one line, so it sits centred under its figure. Write `align: start` on a
   `\figure` in Source and its picture and caption move to the column's start together. Type on
   in the caption until it needs a second line: it turns into a paragraph from the start. Undo.

Rules: [numbering](LANGUAGE.md#numbering-logical-order-and-the-outline). Not implemented:
restarting a count at each page (`reset-at: page`).

### Styles and typography

#### Styles: one cascade

In a **Blank document**, open **Window → Styles**. Choose **New Style from Preset…**
above the empty list. Name the style `BookBody` and choose **Create**. Close **Edit Style**
to see the first style in the list. **Undo** takes its declaration out.

Open **Styles**. Every element takes its properties from its own options, then its own
`style:`, then the `for:` styles that match it, then what it inherits.

Open **Window → Styles**, right-click **quiet** and choose **Show in Source**. The source pane
selects the complete `\style(quiet, …)` declaration. Try it on **for \heading** too. This action
is available only for declarations in the open file.

Right-click **quiet** again and choose **Duplicate**. The list gains `quiet-2`. In Source,
compare the declarations. Right-click `quiet-2` and choose **Delete**, then **Undo** to
bring it back. A second **Undo** removes the copy. The editor picks the first free suffix
from 2 upwards. Duplicate needs a named style in the open file. A style with a
`for:` selector already supplies a default, so the editor leaves Duplicate disabled for it.

The reference count includes any other symbol with the same name, even if it names something
else. It counts written names, so a style applied by a selector has no count. Delete needs a
known zero. In a book, with libraries or scripts, or when the editor cannot check every symbol,
use **Show in Source** to inspect the declaration.

1. The title, `\heading(align: center, tracking: 0.05em){…}`, is centred and tracked
   by its own options and bold by its `for: \heading` style. The third item's own `italic: true`
   comes before its list's style, `steps`, which numbers the items `(1)`, `(2)`, `(3)`.
2. Put the Source caret in the first item's words or click them on the page. Right-click **quiet**
   in the Styles dock and choose **Apply to Element**. The list now has `style: quiet` and its items
   are small, grey and numbered `1.`, `2.`, `3.`. Undo restores `style: steps` on the list.
3. Choose **Type → Edit Style…**: the **Style** list begins with **Document**, the options
   `\document` writes, which every paragraph starts from. Type `10pt` in **Character › Size** and
   press Enter: the text shrinks everywhere a style sets no size of its own. Undo.
4. On page 2, choose **Select objects** and click the note frame: **Object style** shows
   **boxed**, the style giving it fill, stroke and corner. Choose **None** to make the frame
   plain. Undo and check that **boxed** returns. Open the menu beside **Object style** and
   choose **Edit Style…** to see its settings, then close the dialog.
5. The frame's **Fill**, **Stroke** and **Stroke width** show in grey italics: they are
   boxed's. Set **Stroke width** to `2`: Source writes `stroke: (width: 2pt)` on the frame,
   which merges with boxed's stroke, so the line keeps boxed's paint, and the width shows as the
   frame's own. The style and the rectangle that also uses it stay as they were. Empty the field
   and press Enter: the frame's own width goes, and boxed's shows again.
6. Choose **None** in **Fill**: Source writes `fill: none` on the frame, standing over boxed's
   fill. Empty **Fill** and press Enter to restore boxed's fill. Undo four times.
7. Click the small square: it takes its fill, its wrap and its gap from `clear`, so the frame's
   text goes round it. Choose **None** under **Object style** to let the text run straight. Undo.
8. In **Layers**, choose the group around the lower rectangle. Its **Object style** is
   **lifted**. Choose **None** to remove its shadow, then Undo. Select the **badge** artwork
   use in Layers. Its **Object style** is **wrapped**.
9. On page 1, choose **Select objects** and click the bar above "Every figure stands at the
   start". **Align** in Properties reads *Default (Start)*, the place its `for: \figure` style
   gives. Choose **End**: the bar and its caption move to the column's end and Source reads
   `\figure(align: end)`. Choose **Default (Start)**: the option goes and the figure stands at
   the start again. Undo twice.

Rules: [Styles](LANGUAGE.md#6-styles), [object styles](LANGUAGE.md#object-styles),
[Styles in the editor](EDITOR_APP.md#styles).

#### Named story text styles

Open **Publication stories (development)**: an article, a caption and a note, each a story in
frames of its own, and a `caption` style.

1. Click in the caption under the article, right-click **caption** in the Styles dock and choose
   **Apply to Story**: Source writes `text-style:caption` on `\story(caption, …)`, and its text is
   18pt italic on 26pt leading, more than its frame holds, so the status bar reports it overset.
   Undo.
2. Select “A short”, right-click **caption** and choose **Apply to Selected Text**: Source writes
   `\format(caption){A short}`, and those words alone take the style's text. Put the caret between
   “A” and “short” and press Enter: the span closes before the new paragraph and opens again
   after it; Backspace joins them back into one `\format(caption){…}`. Undo.
3. Apply **caption** to “A short” again, select “short” and press Ctrl+I: Source writes
   `\format(caption){A \format(italic: false){short}}`, the word upright while “A” keeps the
   style's italic. Undo twice.
4. Choose **Type → Edit Style…**, pick **caption** and set **Paragraph › Alignment** to
   **Start**: Source writes `align:start` in the style. **Reset** in the field's mark menu removes
   it.

Rules: [what a style applies](LANGUAGE.md#what-a-style-applies),
[formatting](EDITING.md#formatting).

#### Source-owned paragraph styles

Open **Paragraph styles (development)**: a story whose text style is `body`, with its middle
paragraph `\block(caption){Styled paragraph.}`.

1. Click in “Body paragraph.”, right-click **caption** in the Styles dock and choose **Apply to
   Paragraph**: Source writes `\block(caption){Body paragraph.}`, and the paragraph is 18pt italic
   on 26pt leading. Undo.
2. Click in “Styled paragraph.” and apply **body** the same way: its `\block(caption)` becomes
   `\block(body)`, no second block written. Undo.
3. Choose **Type → Edit Style…**, pick **caption** and type `32pt` in **Paragraph › Leading**:
   the middle paragraph's lines open out, and the body paragraphs keep theirs. Undo.
4. Set **Keeps and breaks › Break before** to **Column**: the middle paragraph starts the second
   column of the first frame; **Frame** moves it to the lower frame, **Page** to the second page,
   the paragraph after it following. Undo.

Rules: [\block](LANGUAGE.md#block-align), [breaks and sides](LANGUAGE.md#breaks-and-sides).

#### Paragraph styles and typed Content

Open **Paragraph typography**: Headline, Body and Caption are styles of one story's paragraphs.

1. Click in a Body paragraph: **Properties** names its style in the style bar. Rest the pointer on a
   field: its tooltip says where its value comes from, as the mark at its left edge does, grey for a
   value from the style and blue for one of the paragraph's own. Click the mark beside **Size** and
   choose **Edit Style…**: Edit Style opens on Body, where a change is for every paragraph with the
   style. Close it. A field nothing writes shows, muted, what the paragraph comes to: **Space
   before** its space, **Italic** Off. Its sections are named for the task,
   Character to Baseline grid; Character and Paragraph stand open, and each other opens with a
   click and stays as you leave it. Turn off the switch in the **Hyphenation** header: the mark
   beside it reads **Written on this paragraph**; **Reset** in its menu removes it. The **Drop
   cap** header's switch drops the first letter three lines; turned off, it removes the
   paragraph's own.
2. Choose **Type → New Style from Preset…**, name it `BookBody`, start from **Book body** and
   press **Create**: Source writes only what changes the document's values, so this justified,
   hyphenated document's `BookBody` has `font-size: 11pt` and `leading: 14pt` but no `align`,
   `hyphenate` or `language`. Choose **BookBody** in the style bar's **Paragraph style**: the
   paragraph takes it.
3. In the paragraph that writes `hyphenate:false` itself, the style bar shows **+1**. In its
   **Style Actions** menu choose **New Style from Selection…** and name it `Lead`: Source declares
   `\style(Lead, base: Body, hyphenate: false)` and the paragraph takes it, one Undo step. Undo.
   **Style Actions → Clear Overrides** removes the paragraph's own fields instead.
4. Under **Paragraph rules and box** enter `black` for **Rule below**. The rule appears and
   **Enabled** turns on. Switch it off to clear the fill and all rules in one edit. Switch it
   back on to draw a black outline. Undo twice to recover just the bottom rule, then Undo again
   to return to the original paragraph.
5. Drag from the middle of one Body paragraph into the next and enter `14pt` for **Size**: Source
   writes `\format(font-size: 14pt){…}` round the selected text of each, one Undo step. Undo. With
   the same selection enter `6pt` for **Space after**: each paragraph touched writes it on its own
   scope, one Undo step, and so does a style chosen in the style bar; Update Style and New Style
   wait for one paragraph. Undo, then choose **Insert → Numbered List**. They become one list.
   The toolbar shows **Numbered List** pressed. Choose it again to return to plain paragraphs.
6. The last two paragraphs are styled by trusted Lua: the forwarded one types like any paragraph,
   and the generated one takes no caret.

Rules: [Styles](LANGUAGE.md#6-styles), [GUI controls](EDITOR_APP.md#gui-controls).

#### OpenType

Open **OpenType**: it sets Source Serif, whose OpenType features the styles ask for by property.

1. `digits: oldstyle` in `prose` sets 1874 among the lowercase; `caps: all-small` sets RNLI in
   small capitals; the depths, `digits: lining, digit-spacing: tabular`, line up in a column.
2. `\format(fractions: true){3/4}` is one fraction glyph, and `\format(ligatures: false){office}`
   shows the f, f and i apart.
3. Choose **Type → Edit Style…**, pick **prose** and type `lining` in **Figures**: every date
   stands tall. Undo.
4. Pick **chart** and type `["-zero"]` in **OpenType features**: the soundings' zeros lose their
   slash. Undo.
5. Pick **notice** and choose **Small capitals** in **Capitals**: the notice turns to the face's
   own small capitals. Choose **None**: `caps: none` sets it in the letters as written, whatever the
   style it builds on has. Undo both.

Rules: [OpenType](LANGUAGE.md#opentype).

#### Tracking

Open **Tracking**: `tracking` spaces letters by an em length of the text's own size.

1. The title, `HARBOUR NOTES`, `tracking: 0.1em`, stands apart and still centred. The `open`
   paragraph holds fewer words on a line and the `tight` one more.
2. Click between the T and the E of `NOTES`: the caret stands before the E, after the T's
   spacing.
3. Choose **Type → Edit Style…**, pick **open** and type `0.06em` in **Character › Tracking**: the
   paragraph breaks again. Undo.

Rules: [Tracking](LANGUAGE.md#tracking).

#### Variable fonts

Open **Variable fonts**: Source Serif Variable has a weight axis from 200 to 900, and
`font-weight` draws exactly the instance it names.

1. The title is weight 300, the kicker 650, and the last line steps from 200 to 900.
2. Choose **Type → Edit Style…**, pick **heavy** and type `620` in **Character › Weight**: those
   words lighten and narrow. Undo.
3. **File → Dependencies…** lists, beside the font file, every weight its text is drawn at.
4. In Source write `font-weight: 950` in `heavy`: the words are set at 900, where the axis ends,
   and marked, and **Problems** says that no font here has this weight. Undo.

Rules: [Fonts](LANGUAGE.md#fonts), [selection](LANGUAGE.md#selection).

#### Font collection

Open **Font collection**: one file, `resources/Tinos-Pair.ttc`, holds Tinos Regular at index 0
and Tinos Bold at index 1, and each `\font` names its face by `index:`.

1. The strong words are set in face 1, the rest in face 0.
2. In Source change `index: 1` to `index: 2`: the `\font` is refused, since the file holds no
   third face. Undo.
3. In a new document, **File → Dependencies… → Add font files…** with
   `examples/resources/Tinos-Pair.ttc`: the file is copied once and both faces are declared,
   `index: 0` and `index: 1`.

Rules: [Fonts](LANGUAGE.md#fonts).

#### Font catalogue

Open **Font catalogue**: every family it names is the release's own, with no `\font` and no
file.

1. The text is EB Garamond, the headline Source Sans 3 at weight 600, the listing JetBrains Mono
   and the aside Literata italic.
2. Choose **Type → Edit Style…**, pick **Document** and open **Font family**: it offers Tinos,
   every catalogue family and the release fallback's Noto families. Choose Crimson Pro and press
   Enter: the text is set in it. Undo.
3. In the browser-owned editor, a family's faces are fetched when a document first names it and
   then kept offline.
4. **File → Download Project** carries the faces the document uses, with their licences.

Rules: [Font catalogue](LANGUAGE.md#font-catalogue).

#### Multilingual text

Open **Multilingual text**: its `\document` names Source Serif 4 and Noto Serif Thai; the other
scripts take the release fallback, each in its script's Noto face.

1. The Thai sentence is Noto Serif Thai, Japanese and Traditional Chinese each take their
   region's forms, and every line keeps the paragraph's leading.
2. In Source remove `language: "zh-Hant"` from `traditional`: the paragraph takes the
   Simplified Chinese forms, and Problems warns, asking for a language. Undo.
3. **File → Dependencies…** lists each fallback family the text needs with the characters it
   sets.
4. In **Type → Edit Style…**, **Document**, type `Literata, Noto Serif Thai` in **Font family**:
   Source writes the list. Undo.

Rules: [selection](LANGUAGE.md#selection).

#### Thai line breaking

Open **Thai line breaking**: Thai, Lao, Khmer and Burmese write no spaces between words, and each
line breaks between the words its script's word list finds.

1. The Thai paragraph fills each line and breaks between words, never inside one.
2. In Source change the paginate's `margin: 14mm` to `margin: 24mm`: every paragraph breaks
   again between its words. Undo.
3. In the browser-owned editor, each script's list is fetched when its text is first composed;
   offline, a list never fetched leaves its text breaking only at spaces, and Problems warns once.

Rules: [line breaking](TEXT_COMPOSITION.md#dictionary-line-breaking).

#### Hyphenation rules

Open **Hyphenation rules**: two paragraphs hyphenate the same text, the second narrowed by its
`careful` style.

Click the second paragraph. In **Properties → Hyphenation → Letters after**, step down from
5 to 4. In Source, the paragraph now sets `hyphenate-min-after` to 4 and its style still says 5.
Undo restores the style’s value. Type `2+1` in the same field and press Enter to set 3. Undo.

1. The first paragraph breaks `regis-ters` and `ac-counts`; in the second no hyphen leaves fewer
   than five letters after it, so `registers` stays whole.
2. Choose **File → Document Settings**: **Hyphenation exceptions** shows `harbour-master,
   lighthouse` for `en-us`. Make it `harbour-master`: `lighthouse` breaks again. Undo.
3. Choose **Type → Edit Style…**, pick **careful** and type `2` in **Hyphenation › Letters
   after**: `registers` breaks again. Undo.
4. Pick **Document** and type `1` in **Hyphens in a row**: no two lines in a row end in a hyphen.
   Undo.
5. In Source add `language: "en-GB"` to `\document`: the paragraphs break at British hyphenation
   points. Undo.
6. In **Type → Edit Style…** pick **closing** and set **Paragraph › Alignment** to **Justify, last
   line at the end**: the closing paragraph's last line moves to the right edge
   (`align: end-justify`). Undo.
7. Click in the closing paragraph and choose **Justify, last line at the end** from the text
   toolbar's **More alignments** menu. Check the same choice in **Properties › Paragraph**.
   Only this paragraph gets the setting. Undo.
8. With the caret still there, press Ctrl+E. Check that the paragraph is centred and Source
   shows `\align(center){…}` round it. Give it a font size in **Properties › Paragraph**: Source
   has one `\block(align: center, font-size: …)`. Undo both and try Ctrl+L for Start, Ctrl+R for
   End and Ctrl+J for Justify.
   Start and End follow the paragraph direction. If a browser reserves a key, use the same
   button in the Text toolbar.
9. Choose **File → Examples → Anchored objects** and click Figure 1. Press Ctrl+R, or the button in
   its toolbar: the figure moves to the column's end with its caption, and Source shows
   `\figure(can, align: end)`. Undo. Drag over the paragraphs before and after it and press Ctrl+R:
   the text is aligned and the figure goes with it. Undo.

Rules: [Hyphenation](LANGUAGE.md#hyphenation),
[language packs](TEXT_COMPOSITION.md#packs-on-first-use).

#### Discretionary hyphens

Open **Discretionary hyphens**: `\-` marks where a word may break, showing a hyphen only where a
line ends there.

1. The columns do not hyphenate, yet `harbour\-master` and `moor\-ings` break at their marks; the
   other marks fall inside lines and show nothing.
2. Put the Source caret between `harbour` and `master` in the second paragraph and choose
   **Insert → Discretionary Hyphen**: Source writes `\-`, and the word may break there. Undo.
3. On the page, put the caret at the start of a paragraph and type `--` followed by a space.
   Source writes `\--` to keep those characters from opening a comment.
4. Undo, then click the right edge of the `r` before the visible hyphen in `harbour-`. Press
   **Shift+Enter**. The caret stands at the start of the next line, before the discretionary
   hyphen. Press Delete to remove the mark. In Source, the line break stays and `\-` is gone.
   Undo twice to restore both.

Rules: [spaces, tabs and hyphens](LANGUAGE.md#space-newline-tab-nobreak-blankline-break).

#### Writing direction

Open **Writing direction**: an English and Hebrew harbour sign.

1. Each paragraph reads as its first strong letter does: the English start at the left, the
   Hebrew welcome at the right. The ferry notice is Latin text whose style writes
   `direction: rtl`, so it starts at the right.
2. Click in the paragraph under the heading and choose **Right to left** for **Properties ›
   Paragraph › Direction**: Source writes `\block(direction: rtl){…}`, and the lines move to the
   right edge. **Reset** in the field's mark menu removes it.
3. Choose **Type → Edit Style…**, pick **gloss** and choose **Right to left** in **Paragraph ›
   Direction**: the gloss moves to the right edge. Undo.
4. The timetable's stop is the line's end, its left edge in right-to-left text, so each time
   stands at the left.
5. Click in the Hebrew welcome and choose **Left** in the Text toolbar's **More alignments** menu:
   Source writes `\block(welcome, align: left){…}`, and its lines keep to the left edge. **Left** and
   **Right** are those sides in either direction; **Start** and **End** follow it. Undo.

Rules: [Prose and formatting](LANGUAGE.md#prose-and-formatting).

#### Indents

Open **Indents**: `start-indent` and `end-indent` narrow a paragraph, and `first-indent` moves its
first line alone.

1. The document indents first lines 6mm, but the paragraph after the heading starts flush, as
   books set it; so does the one after the pull quote, whose style says `indent-next: false`. The
   quote stands between two 15mm indents, and each glossary entry hangs (`start-indent: 12mm,
   first-indent: -12mm`).
2. Choose **Type → Edit Style…**, pick **Document** and type `12pt` in **Paragraph › First-line
   indent**: the indented first lines move, the flush ones stay. Undo.
3. Pick **pull** and type `0` in **End indent**: the quote widens to the right edge. Undo.
4. Click in the pull quote and, in Properties under **Keeps and breaks**, tick **Indent the next
   paragraph**: the quote writes `indent-next:true` and the paragraph after it indents. Undo. A
   heading shows the box clear; the box is offered only on a heading or a block.
5. The list at the end stands a step in from the text of its block, itself 12mm in. Click in its
   first item: under **Paragraph**, **Start indent** shows that step alone, 18 pt, muted. Type
   `10mm`: the item stands 10mm in from the block's text. Undo.

Rules: [Indents](LANGUAGE.md#indents).

#### Drop caps

Open **Drop caps**: `drop-cap: 3` sets a paragraph's first letter three lines deep.

1. The opening O stands three lines deep, bold and red from `drop-cap-style: capital`; the
   chapter's `drop-cap-letters: 4` drops the whole word.
2. Click just before the O and type `W`: the W is the cap now. Backspace.
3. Choose **Type → Edit Style…**, pick **opening** and type `2` in **Drop cap › Drop cap
   lines**: the caps are two lines deep. Undo.

Rules: [Drop caps](LANGUAGE.md#drop-caps). Not implemented: the caret's height at the cap, which
is its first line's.

#### Tabs

Open **Tabs**: `\tab` moves the text after it to its paragraph's next stop.

1. The programme's rows line up in three columns at `tab-stops: [18mm, 55mm]`. In Source change
   the first stop to `30mm`: every row's second column moves. Undo.
2. Put the Source caret after `9:00 ` and choose **Insert → Tab**: Source writes `\tab ` and the
   text moves on to the next stop. Undo.
3. The prices stand on their decimal points (`align: decimal`), and the timetable's times end at
   the right edge after a dotted leader. Type more of a place name there: the dots give way and
   the time stays.

Rules: [Tabs](LANGUAGE.md#tabs).

#### First-line styles

Open **First-line styles**: `first-line-style: smallcaps` sets the first line of each opening in
small capitals, wherever composition ends it.

1. Click at the start of the first opening and type a few words: the small capitals follow the
   new first line, and Source holds only your words. Undo.
2. Choose **Type → Edit Style…**, pick **opening** and choose `capital` in **First line › First
   line style**: the first lines turn red in the text's capitals. Undo.
3. Click in the plain paragraph under “The harbour” and choose `capital` for **Properties ›
   First line › First line style**: that paragraph alone gains it. Undo.

Rules: [First-line styles](LANGUAGE.md#first-line-styles).

#### Baseline grid

Open **Baseline grid**: `baseline-grid: 12pt` on the document and `baseline-grid-align: true`
on `body` set every line on a grid 12 points apart.

1. The two columns' lines stand level across the gutter, though the headings and the quote have
   their own sizes and spaces.
2. Choose **View → Baseline Grid**: faint lines show the grid on screen only.
3. With nothing selected, enter `24` for **Properties › Text defaults › Baseline grid**: the text
   stands double spaced. Undo.
4. Choose **Type → Edit Style…**, pick **quote** and choose **Off** for **Baseline grid › Align to
   baseline grid**: the quote is set at its own leading, off the grid. Undo.

Rules: [Baseline grid](LANGUAGE.md#baseline-grid).

#### Desired spacing

Open **Desired spacing**: each justification range has a `desired` value every line is set at,
from which a justified line stretches or shrinks.

1. The justified and the ragged paragraphs both set their spaces at 90%; only the justified one
   widens them. The `airy` paragraph stands looser, the `close` one tighter.
2. Choose **File → Document Settings**: under **Composition**, set **Word spacing** Desired to
   `100`: every paragraph breaks again. Undo.

Rules: [Justification](LANGUAGE.md#justification).

#### Paragraph keeps in native frames

Open **Paragraph keeps (development)**: two stories, `split` and `chain`, each threaded from a
small frame to a larger one.

1. Choose **Type → Edit Style…**, pick **body** and type `8` in **Keeps and breaks › Lines before
   a split**: the `split` paragraph moves from the small frame to the larger one. Undo.
2. Type `1` in **Keep with next (lines)**: the `chain` story's two paragraphs move to the lower
   frame together. Undo.

Rules: [Keeps](LANGUAGE.md#keeps).

#### Keeps

Open **Keeps**: a two-page harbour log.

1. Each heading keeps with the first two lines of its text (`keep-with-next: 2`), and the
   notice, `keep-together: true`, opens page 2 whole.
2. Choose **Type → Edit Style…**, pick **notice** and set **Keeps and breaks › Keep lines
   together** to **Off**: three of its lines stay on page 1. Undo.
3. In Source change the document's `leading: 1.3em` to `13pt`: the text stays, and the larger
   headings close up, since `1.3em` is relative to the size of a line's text. Undo.
4. With **Keep lines together** **Off** again, delete "above the slipway" in the notice: three of
   its four lines would stay on page 1 with one alone on page 2, so page 1 ends a line early and
   two go on, since `orphans` and `widows` are 2 unless written. Type `0` in **Keeps and breaks ›
   Lines after a split**: three lines stay and one goes on. Undo.

Rules: [Keeps](LANGUAGE.md#keeps), [relative values](LANGUAGE.md#relative-values).

#### Breaks

Open **Breaks**: harbour notes in two columns, whose second column and second page each start
after a `\break`.

1. Click at the start of the moorings paragraph and press **Backspace**: the column break goes,
   and the paragraph follows the first in its column. Undo brings it back.
2. Click before "High water" and press **Ctrl+Enter**: Source writes `\break(page)` and the
   paragraph splits there, its second part starting page 2; words that were bold on both sides
   stay so. **Ctrl+Shift+Enter** writes `\break(column)`, and **Insert → Frame Break**
   `\break(frame)`. Undo.
3. In Source change `\break(page)` to `\break(right)`: a problem says the document needs a
   binding for sides. Undo.

Rules: [breaks](LANGUAGE.md#space-newline-tab-nobreak-blankline-break), [Keeps](LANGUAGE.md#keeps).

#### Line endings

Open **Line endings**: notes for visiting yachts in two columns under a three-line title.

1. The title breaks into three even lines: a heading's built-in look balances its lines
   (`balance-lines`). Click in it and set **Properties › Justification › Balance ragged lines** to
   **Off**: Source writes `balance-lines: false`, and "Yachts" stands alone on the last line. Undo.
2. The first column ends on "Visiting", whole: the document sets `hyphenate-across: false`, so no
   automatic hyphen ends a column. Click in the moorings paragraph and set **Hyphenation ›
   Hyphenate across** to **Columns and pages**: the column ends "Visit-" instead. Undo.
3. **Columns, not a page turn** (`spread`) allows a hyphen at a column's end but not before a page
   turn; the **Book** starter sets it.

Rules: [Justification](LANGUAGE.md#justification), [Hyphenation](LANGUAGE.md#hyphenation).

#### Split paragraphs

Open **Split paragraphs**: `split: 2` sets the ingredients in two lanes side by side, and
`split: 3` the glossary in three.

1. The twelve ingredients stand six in each lane; the method paragraph starts below the taller
   lane.
2. Click before “Salt and pepper” and type `X`: it goes into that lane's line. Backspace. Press
   Down from the first lane's foot: the caret goes on to the second lane's top, as columns read.
3. Choose **Type → Edit Style…**, pick **ingredients** and type `3` in **Columns: span and split › Split
   (lanes)**: the list stands in three lanes of four. Undo.

Rules: [Split paragraphs](LANGUAGE.md#split-paragraphs).

#### Spanning paragraphs

Open **Spanning paragraphs**: a three-column article whose title and quote span all the columns
(`span: all`) and whose note spans two.

1. The title stands across the top; the quote stands across all three columns between two
   balanced bands of text.
2. Click at the start of the third column's top line and press Up: the caret goes to the second
   column's last line, as the text reads.
3. Choose **Type → Edit Style…**, pick **quote** and type `2` in **Columns: span and split › Span**: the quote
   stands across two columns. Undo.

Rules: [Spanning paragraphs](LANGUAGE.md#spanning-paragraphs).

#### Balanced columns

Open **Balanced columns**: `column-balance: true` ends a page's columns level, and
`column-rule:` draws a line down each gutter.

1. Page 2's two columns end level; the summary frame's three columns end level at the top of its
   tall frame.
2. Click a `notes` page in **Pages** and turn off **Properties › Text flow › Balance the
   last page**: page 2 fills its left column first. Undo.
3. With **Select objects**, click the summary frame and choose `black` for **Column rule**: both
   gutters hold solid black rules. Undo.
4. A paragraph's lines are broken together, so an edit may also move the lines before the caret:
   choose **Edit text**, click in the text and choose **Line** in **Properties › Justification ›
   Composer**. That story now breaks line by line and keeps the lines above still. Undo.
5. To set the default for the whole document, choose **File → Document Settings** and set
   **Composition › Composer** to **Line**. In Source, the document now says `composer: line`.
   A story or style with its own choice keeps it. Undo restores the previous default.

Rules: [Balanced columns](LANGUAGE.md#balanced-columns), [column rules](LANGUAGE.md#column-rules).

#### Glyph scaling, letter spacing and optical margins

Open **Glyph scaling and letter spacing**, then **File → Document Settings**: under
**Composition**, **Word spacing** reads 100 throughout, **Glyph scaling** 99 to 101 and **Letter
spacing** -0.4 to 0.8, so justified lines adjust glyph widths and letter spacing, not spaces.

1. Set **Glyph scaling** Max to `100.4`: Source writes only that part,
   `glyph-scaling: (min: 99%, max: 100.4%)`, and the justified lines compose again.
2. Set **Glyph scaling** Min and Max to `100`: letter spacing alone takes up the width. Undo
   each change.
3. **Optical margin alignment** writes `protrusion:`, hanging punctuation, hyphens, quotes and
   letters such as A, V and W past the margin, by the font's own amounts where it carries them.
   Open **Optical edges**: in its drop-cap paragraph, the line beside the cap starts at the cap's
   edge, its opening quotation mark not hanging toward it. Click in “Short final line.” and choose
   **End** for **Properties › Paragraph › Alignment**: its closing quotation mark hangs past the
   right margin; **Centre** hangs both marks, the line centred between them. Undo each change.
4. Open **Font margins**: its first paragraph is set in Litryn Margin Bounds, a demonstration font
   that carries its own optical margin amounts (OpenType `lfbd` and `rtbd`), and its quotation
   marks, full stops and hyphens hang farther past the margins than the same marks in the Tinos
   paragraph below it, which take microtype's amounts.
5. Its third paragraph writes `protrusion-amounts`, a table of its own: its full stops, commas and
   quotation marks hang their whole width. Click in it: **Properties › Justification › Protrusion
   amounts** shows a row per entry, its characters and its **Left** and **Right** hangs in percent.
   Set the first row's **Right** to `50`: Source writes `right: 50%` and its full stops and commas
   hang half as far. **Add Characters** adds a row (type `-` and a Right of `100` to hang hyphens
   whole); a row's remove button removes it. The same list stands in **Type → Edit Style…** for a
   style and under **File → Document Settings › Composition** for the document. Undo each change.

Rules: [Justification](LANGUAGE.md#justification).

#### Explicit typography preferences

Open **Typography preferences**, then **File → Document Settings**.

1. Under **Composition** drag the **Hyphen penalty** slider from **Better spacing** toward
   **Fewer hyphens**: on release Source changes that one value. Type `100000` in its field, and a
   hyphen becomes the composer's last choice, never forbidden. Undo.
2. For a paragraph of its own, use **Properties** for text; for a shared style, **Type → Edit
   Style…**; for a new style, **Type → New Style from Preset…**.

Rules: [Hyphenation](LANGUAGE.md#hyphenation),
[settings](TEXT_COMPOSITION.md#settings-and-defaults).

### Pages and layout

#### Choosing a page

1. Open **Page references** and click in the text on page 2. Open **Page**. The settings and move
   commands name the flow `guide`. **Delete Page** names page 2 and is unavailable because the text determines
   how many pages it needs.
2. Choose **Add Page**. The selection in **Pages** moves to the new last page. Open **Page** again.
   **Delete Page** now names this page and can remove it. Undo the addition.
3. Choose **Page → Add Text Flow** and type a few words. They appear in the new flow. Undo the
   words and the addition.

#### Canvas walkthrough

Open: **File → New…**, **Event notice**: one page with a title frame over a night sky, a notice
frame and a footer frame.

1. In **Design** (Ctrl+Shift+2), choose **Draw text frame** (T▢) and drag a rectangle below the
   notice: Source gains `\frame(frame1, …)` and `\story(story1, through: frame1){}`, one Undo
   step, and the caret is in the new frame. Type a sentence.
2. In **Pages**, press **Add Page** (the first icon under the pages). Choose **Select objects** (↖),
   click the new frame, press the blue square beside its foot (**Draw next threaded frame**)
   and drag on page 2: the story's list reads `through: [frame1, frame2]`, and its text runs on
   from one frame into the other. Properties' **Story** section lists the thread's frames, with
   ↑ and ↓ to reorder them.
3. With the frame selected, Properties shows **Position and size**, **Columns**, **Text inset and
   alignment**, **Story**, **Fill and stroke** and **Shape and text on a path**. Type `2` in
   **Columns** and press Enter: Source writes `columns: 2`, one Undo step, with no Apply button,
   and the columns stand 4mm apart until **Gutter** says otherwise. A refused value says why under
   its field. Undo. Under **Text inset and alignment** type `3mm` in **Inset**: the text moves in
   from every edge. Press the chain beside it and type `8mm` in **T**: Source writes the four
   edges, `inset: (top: 8mm, …)`; press the chain again and they are one length. Undo each.
4. Drag the first frame a little: only its `x` and `y` change in Source. Drag its lower-right
   square: its size changes. Undo both.
5. Choose **Place PNG image** (▧), pick `examples/resources/gradient.png` and drag its width (a
   click places it at its natural size): Source writes `\image("images/….png", x: …, y: …,
   width: …)`, and the height follows the picture. With it selected, choose **Cover** in **Fit**
   under **Fitting** in Properties: a `\group(…, fit: cover){…}` holds the image, its box the
   rectangle the picture filled, so nothing moves, and the picture stays selected.
6. Flick the picture fast far past the page's right edge: it stops with a quarter inch of it still
   on the page, and the arrow keys take it no farther. Undo. Drag the first frame down onto page 2:
   it stops at its page's foot and the canvas says a text frame moves within its own page. Undo.
   Choose **Draw rectangle**, drag one on page 1, choose **Select objects** (↖) and drag the
   rectangle down onto page 2: its outline follows onto that page as soon as the pointer is on it,
   though the rectangle, held at page 1's foot, still covers page 2's top there, and the release
   moves its `\rectangle` into page 2's body in Source, still chosen. Undo. In Source change `frame1`'s `x:`
   to `40in`: **Review**'s Problems warns that it stands wholly off its page; press **Bring onto Page**
   there and the frame stands at the page's right edge, one Undo step.
7. Click page 2 in Pages and choose **Page → Move Page Earlier**: the page and its frame stand
   first, and the story keeps its order. Undo.
8. **File → Download Project**, then open the `.litryn-project` with **File → Open…**: the document
   returns with its picture. **File → Export…**, **Download PDF** writes the pages.

Rules: [\frame](LANGUAGE.md#frame), [\story](LANGUAGE.md#story), [\group](LANGUAGE.md#group),
[lengths the editor writes](PUBLISHING.md#source-ownership-and-editing).

#### Continuous pages walkthrough

Open **Continuous pages**: a cover, the paginate `guide`, whose pages grow and shrink with its text,
and a back page.

1. **Pages** lists the cover, then the guide's pages, `guide · 1`, `guide · 2`, …, each with its
   number at the foot, then the back page. The guide's pages are made from its text and are never
   written to Source.
2. Click at the end of the guide's last paragraph and type, pressing Enter between short
   paragraphs: when the last guide page fills, a new one appears before the back page. Undo until
   the text is gone: the page goes with it.
3. Click a `guide` page in Pages: Properties shows **Text flow**. Type `4in` in **Top
   margin** and press Enter: Source gains `margin:(top:4in)` on the paginate, and every guide page's
   text moves down, so the guide takes another page. A length takes any unit (`100mm`, `3/8in`,
   `1in + 6pt`). Undo.

Text set in frames, as the title and the colophon are, never continues onto made pages: what does
not fit is overset ([Starter files, Fit and Extend](#starter-files-fit-and-extend)).

Rules: [\paginate](LANGUAGE.md#paginate), [continuation](PUBLISHING.md#continuation).

#### Page settings

Open **Page settings**: `\document(size: a5, margin: (…), paper-color: cream, slug: (bottom: 12mm),
decorations: (first: band), footer: (first: none, rest: {Page \page-number}))` is said once, and
each page producer says only what differs.

1. The essay says nothing about its pages: its first page has the band, its second the footer. The
   notes give a wider left margin, two columns and their own `rest:` footer, *Notes, page N*; their
   first page keeps the document's band and no footer.
2. The back page names no paper, so it is A5, and `footer: none` leaves its number off. Its fill
   is `area: bleed`, its colophon `area: margins`, boxes of the page that follow the paper; the job
   line below it stands in the slug.
3. Click a `notes` page in Pages: Properties shows **Text flow**. Type `1.5in` in **Left
   margin** and press Enter: Source changes only the `left:` entry of the notes' margin. Choose
   **A4** in **Paper**: the notes gain `size:a4` and only their pages turn A4; **None** takes it
   away. Undo both.
4. Choose **File → Document Settings**: under **Paper and output**, type `white` in **Paper
   colour** and press Enter: the pages turn white in the editor, and the PDF is the same either way,
   since output never prints the paper. Undo.
5. In Source change `size: a5` to `size: a4`: every page follows, the back page's fill and colophon
   included. `size: a7` is a problem that lists the papers. Undo.

Rules: [\document](LANGUAGE.md#document), [\paginate](LANGUAGE.md#paginate),
[\page](LANGUAGE.md#page).

#### Spread

Open **Spread**: a `\spread` of two 6in × 9in pages, with a photograph written once in spread
coordinates that runs across the spine.

1. The two pages stand side by side; **Pages** marks the first *spread* and the second *beside*.
   Each page's tint is `area: bleed`, yet it stops at the spine: a spread's pages bleed only at
   their outer edges.
2. The dark caption band is on the `notes` layer, so it paints over the pages' own frames; the
   tints, on `art`, paint under everything.
3. The map spread is written in the text of the paginate `notes`, after its first paragraph: it
   stands after that page, and the text goes on as though it were not there.
4. **Layers → Document layers**: **Hide** on `art` hides the tint on every page, and
   **Lock** keeps everything on it from being picked on the canvas. Source does not change. Show
   and unlock it again.
5. In Source write `arrange: column` on the first spread, `\spread(arrange: column){`: the second
   page stands under the first, and the photograph's second part moves with it. Undo.

Rules: [\spread](LANGUAGE.md#spread), [layers](LANGUAGE.md#layers-and-output).

#### Facing pages

Open **Facing pages**: `\document(binding: left)` gives every page a side, page 1 a right page.

1. **Pages** lists each page with its side. The margins are `(inside: 22mm, outside: 14mm)`, so
   each spread is symmetrical about its spine, and each folio stands at its page's outer corner.
2. Each chapter starts on a right page (`break-before: right` in the level-1 heading's style). The
   first chapter fills one page, so page 2 is marked **blank** and paints nothing; page 3 is
   marked **opens** and, as `first: none` asks, has no folio.
3. In Source delete the line `\heading{Spreads}`: the second chapter runs on from page 1
   and the blank page goes. Undo.
4. In Source delete `binding: left,`: Problems locates the side decorations and the break to a
   right page, since without a binding pages have no sides. The margins stay: every page is read as
   a right page of a left-bound document, `inside` at its left. Undo.
5. The chapter headings use `align: outside`. Click in **Sides** and choose **Inside** in
   **Properties → Paragraph** or **More alignments** in the Text toolbar. The heading moves
   to the spine. Undo restores its place at the outer edge.
6. On the last page, **Measuring the margins** and its table stand on the right, the rule and
   **At the spine** on the left. In Source, change the chapter style’s `break-before: right` to
   `break-before: page`. The last page is now a left page. The table and rule trade sides.
   Look at the full stop after **Measuring the margins**. With `protrusion: true` it hangs
   beyond the right edge on the right page. On the left page the text aligns to the left
   and the full stop stays with the text. Undo to put them back.

Rules: [binding](LANGUAGE.md#document), [breaks and sides](LANGUAGE.md#breaks-and-sides).

#### Page numbers

Open **Page numbers**: every page counts in page order. The cover is page 1 and shows no number
(`numbering: none`), the preface counts in roman numerals and the chapter starts again at 1.

1. The chapter's footer, `Page \page-number of \page-count`, reads Page 1 of 2, then Page 2 of 2.
   **Pages** marks each page whose label is not its place: *no number*, *ii*.
2. Click the preface page: **Properties › Page** names its numbering's owner, `front`. Choose
   **I, II, III** in **Numbering**: Source writes `numbering:upper-roman` there and the footer
   reads II. **As before it** removes the option. Undo.
3. Click a chapter page, choose **Format…** in **Numbering**, type `x-{n}` and press Enter: the
   footers read Page x-1 of x-2. Type `5` in **Start at**: the chapter counts from x-5. Undo both.
4. Type at the end of the chapter until it needs a third page: every footer counts 3.
5. **File → Export…**, **Download PDF**: the PDF reader shows the same page labels.

Rules: [\page-number, \page-count](LANGUAGE.md#page-number-page-count),
[numbering](LANGUAGE.md#numbering-logical-order-and-the-outline).

#### Headers and footers

Open **Page numbers** again. A header and a footer are text in the page's margins
([LANGUAGE](LANGUAGE.md#headers-and-footers)), written on the document, a paginate or a page.

1. Click a chapter page with nothing selected and open **Properties › Header and footer**: it shows
   the document's (**For**: Document), empty. Choose `chapter` in **For**: its Footer reads
   `Page \page-number of \page-count`.
2. Choose Document, type `The Lower Reach` in **Header** and press Enter: Source writes
   `header:{The Lower Reach}` into `\document`, and every page shows it centred at the top, the
   cover too, one Undo step. Choose `chapter`: its Header shows the text greyed, inherited.
3. Turn on **Different first page**: the chapter's own header splits into **Header, first page**,
   empty, and **Header, other pages**, which keeps the document's text. Source writes
   `header:(first: none, rest: {The Lower Reach})` on the paginate, and the chapter's opening page
   has no header. Undo twice.
4. Double-click the footer of a chapter page: the caret goes into that page's footer and the rest
   of the page dims, as in Word. Press Home and type `Folio `: every chapter page's footer reads
   Folio Page … of 2, and Source writes it into the chapter's `footer:`. The numbers are atoms:
   the caret stands either side of each, never inside. Press Escape, or click in the text, to go
   back. Undo.
5. On a new **Blank** document choose **Insert → Page Number**: Source writes
   `\document(footer: {\page-number})` and the page shows 1 at its foot. Choose **Insert →
   Header**: the caret waits at the top of the page, which dims. Type `Draft`: the first letter
   writes `\document(header: {D})` and the rest follows, the caret in the header; a double-click
   in an empty top margin does the same. Undo. In the **Continuous pages** example (**File →
   Examples…**), whose guide writes its own footer with the number, Page Number on a page of the
   guide says that footer already holds it; on the cover it writes the document's, which the cover
   and the back page show.
6. In Source write `\style(for: \footer, align: end)`: the numbers move to the right edge. In a
   document with a `binding`, `align: outside` puts them at each page's outer edge.
7. Open **Page settings**. The essay's second page has a right-aligned footer. Double-click its
   words. In **Properties**, **Alignment** shows **End**. Choose **Start**. The other essay pages
   with that footer follow. Undo. Choose **Insert → Quote**. In Source, only that footer's
   paragraph is inside `\quote{…}`. Undo.
   Scroll to the second page of the notes. Its footer is a list. Type in the item and check that
   the other notes pages with that footer change, while the essay keeps its own footer. Undo again.

Each **Header** or **Footer** field in Properties takes one line of source with matching braces.
**Insert → Page Number** uses the same fields. On the page or in Source you can use several
paragraphs, headings, lists and quotations. Keep the selection within one version of a header
or footer, such as the first page's.

A cover leaves out what the document writes with `\page(cover, header: none, footer: none)` in
Source. A header written in another file of a book takes no caret here; it is typed in that file.
A header too tall for its margin is a problem and moves nothing.

#### Title and author

Choose **File → New…** and **Classic report**: the text opens with
`\title{Reopening the Reading Room}`, a line naming the study and `\author{Ruth Okafor}`, centred,
and below them the summary, not indented ([LANGUAGE](LANGUAGE.md#title-author)); the report's `for: \title` and
`for: \author` styles set their size, colour and space.

1. Click in "Reopening the Reading Room" and type: the title changes as any text does, one Undo
   step. It is no heading: the **Outline** lists Background, Findings, Options and Recommendation
   at level 1.
2. **File → Export…**, **Download PDF**: the PDF reader's document properties give the title
   and Ruth Okafor as its title and author.
3. Click in "Background" and choose **Insert → Title**: Source writes `\title{}` at the start of the
   text with the caret in it; type a second title and Undo. In a page's own frame text it opens that
   frame's text.
4. Open **Book** from **File → New…**: its first page has the title and author, and every left page
   after a chapter's first prints the title, `\ref(\title)`, at its head.

#### Dates

Open **Dates** from **File → Examples…**: the letter's dates are today's, the long date in each
text's language, English, Danish and French, and the minutes' month and the gauge readings' ISO
date in the formats `\today(format: …)` names ([LANGUAGE](LANGUAGE.md#today)).

1. In Source add `date: "2026-12-14"` to `\document`: every date becomes 14 December 2026, in its
   language. Undo.
2. Click after "Dear Ms Ward," and choose **Insert → Date…**: the dialog shows today in each
   format. **Insert** writes the long date as text, which never changes; Undo.
3. Choose **Insert → Date…** again, tick **Update when the document opens** and pick the month and
   year: Source writes `\today(format: "{month} {year}")`, which prints the month the document is
   opened in.

#### Running heads

Open **Running heads**: each chapter is a paginate; its opening page has only the folio (`first:`),
every other page (`rest:`) a head and the folio, read from where the headings were set.

1. Page 2's head reads The river on the left and 1.3 The ford on the right: the chapter current on
   the page, and the first section that begins there (`which: first`). The folio reads Page 2 of
   6. The heads take no caret.
2. In Source rename `The ford` to `The paved ford`: page 2's head follows. Undo.
3. Choose **Page → Decorations…**. Choose the artwork `head`, its text frame `section`, **Heading
   level** 2, **Which heading** **Last on the page** and **Shows** **Title**, and press **Insert
   running head**: Source writes `\ref(\heading(level: 2), which: last, show: title)` at the end of
   that frame's text, and each head adds the last section on its page. Undo.
4. In Source write `\ref(\heading(level: 1), show: title)` in a chapter's own text: Problems locates
   it, since a running head there could move the text it reads. Undo.
5. Click before "Where the path drops" and press **Ctrl+Enter**: Source writes `\break(page)`, and
   the page it opens has the head and the folio (`rest:`), since `first:` is where a paginate or a
   `break-before` starts a page. Undo.

Rules: [\link, \ref](LANGUAGE.md#link-ref), [decorations](LANGUAGE.md#paginate).

#### Reusable header

Open **Reusable header**: the artwork `brand`, a mark, a rule and a title frame written `{\body}`,
is used on the cover and twice on the back page, each use with its own title. Its rule, colour,
dash, rule end and mark size are inputs with defaults.

1. Choose the back page in **Pages**: in **Layers** each use is a row `brand (use)`. Select the
   lower one: its inputs are fields showing what this use gives. Type `3.5in` in `rule` and press Enter: only its
   rule lengthens, one Undo step. Type `2mm` in `tone`: refused, since `tone` is a colour, and
   Source is unchanged.
2. Select the back page's upper use, which writes `width: 2.5in`: the whole brand is scaled to
   2.5in wide. Type `0.4in` in **Height**: the use writes `height: 0.4in` in place of its width.
   Undo.
3. In Source change the artwork's `mark: 0.4in` to `0.6in`: the cover's mark and the scaled one
   grow; the lower use gives its own `mark` and keeps it. Undo.
4. The paginate's decoration is a call, `\folio(band: sand, prefix: "Page"){Field Notes …}`: its
   body is the name in each footer, and `prefix` is a choice of `"page"`, `"Page"` and `"Folio"`.
   Change `"Page"` to `"Folio"`. Every footer follows. `"Leaf"` is a problem located there.
5. In Source, replace `From \emph{\body}` in the folio with
   `\list(kind: numbered, start: 4){\item{\body}}`. Check that the name starts with **4.**
   and the page number on the right is unchanged. Undo.
6. Under **Shapes and artwork** in Layers, choose the cover in Pages and press **Place on Page**
   beside `brand`: `\brand` is written at the end of the cover's body, drawn at its top-left
   corner, one Undo step.

Rules: [\artwork, \body, \choice](LANGUAGE.md#artwork-body-choice),
[reusable compositions](PUBLISHING.md#reusable-compositions).

#### Detached decorations and the mask tool

Open **Master pages**. These tools write a copy into Source once; nothing stays linked. What is
shared live is a decoration, an artwork or a style. Copying a designed page's layout into another
page has no control yet; it returns with parent pages.

1. Select page 1 in **Pages**, choose **Page → Decorations…**, the artwork `furniture`, and press
   **Detach a copy**: the rule and the folio become page 1's own content, and its list is
   `decorations: none`. The folio still reads *page 1*. Edit its text on the canvas: the artwork's
   folio does not change. Undo.
2. Select the blue picture on page 1 and choose **fade** in **Properties › Mask**:
   `\group(mask: fade){…}` wraps it and it paints through the ellipse's alpha. **None** takes the
   mask off.
3. Right-click page 1 in Pages and choose **Delete Page**: the page goes with its picture, caption
   and frame, and the story keeps its text with `through:[]`, set nowhere until a frame takes it.
   Undo. A page a paginate makes offers no Delete Page.

Rules: [copies](PUBLISHING.md#source-authoring-assistance), [\group](LANGUAGE.md#group).

#### Decorations

Open **Decorations**: both pages carry the `editorial` artwork, a header and a page number that
its Lua counts, read-only on the canvas.

1. Click page 2 in Pages and choose **Page → Decorations…**: Properties opens the page's
   **Decorations**, which reads `Paints editorial before its content.` Choose `band` in
   **Artwork** and press **Add**: the band paints across the top of that page, and Source reads
   `decorations:[editorial, band]`.
2. **Remove last** takes it off again. Undo twice restores the source.
3. In Source change `Litryn journal` in the `editorial` artwork: the header changes on both pages.
   Undo.

Rules: [decorations](LANGUAGE.md#paginate), [\artwork](LANGUAGE.md#artwork-body-choice).

#### Reorder authored pages

Open **Publication stories (development)**: an article threaded through two pages, a caption and
a note, each in frames of its own.

1. Click page 1 in **Pages** and choose **Page → Move Page Later**: the caption and its frame move
   to the second page, and the article keeps its thread order. In Source the two `\page`
   declarations have changed places, and page 1 stays selected.
2. Type in the caption, then Undo twice: the text and the move are taken back.

On the first page **Move Page Earlier** says the page has no neighbour there, as **Move Page
Later** does on the last. A page a paginate makes moves its whole paginate.

Rules: [\page](LANGUAGE.md#page).

#### Starter files, Fit and Extend

**File → New…** shows a gallery: **Blank document** (a blank page) first, then the templates,
each an ordinary file from `examples/starters/` listed in `starters.json`, with its first page.
Choose a category on the left, or type in **Search templates** (it reads names, categories and
descriptions, ignoring case and accents); point at a template to mark it and see it larger beside
the grid, and click it, or press Enter or **Create document**, to start. There are letters, CVs, invoices, minutes, a
proposal, reports, a paper and a thesis (with contents, footnotes and page numbers),
newsletters, a magazine feature, a brochure, flyers and posters, a square social post, menus,
invitations, business cards, certificates, recipes, a planner, a calendar and two books. A
template is copied into a new document with no link back, its pictures with it, and opens with
no problem; every look is a named style, so the Styles panel changes it throughout. Try it:
search for *café*, choose **Café menu**, and in Styles change the `dish` style's font: every dish
follows. Each starter is written as the examples are: a space after each `,` and `:`, no option that restates its default, the page size once on
`\document`, and text that fits one frame written in that frame. Book binds A5 pages on the left,
sets justified text with protrusion, slight glyph scaling and an indented first line, opens each
chapter on a right-hand page, and keeps automatic hyphens from carrying a word over a page turn
(`hyphenate-across: spread`): choose it, and its title page stands alone, Chapter one opening on
page 3 after a blank left page.

Open **Fixed capacity**: the story's frame is too short, so the status bar reports it overset and
export is blocked.

1. Choose **Select objects**, click the frame and press **Fit frame to text** in Properties'
   **Story** section: its `height` changes in Source and the overset clears. Undo.
2. Press **Add frames for its text**: new `\page` and `\frame` declarations follow the first page, the
   story's `through:` names the new frames, and each copies the first frame's fill and corner. The
   empty page and the rule are untouched. Undo removes it all in one step.
3. Save the source (**File → Save**) and compile it with `litryn compile`: it needs no editor
   state.

Rules: [\frame](LANGUAGE.md#frame), [capacity](PUBLISHING.md#canvas-capacity-and-order).

#### Layers walkthrough

Choose Page 1 in **Pages**, then open the **Layers** tab. It lists the page's tree, front at the
top: the Line, `note-frame`, `headline-frame`, a Group holding two Rectangles, and at the bottom,
painted first, the decoration `folios`. Its row of icons is Group, Ungroup, Bring Forward, Send
Backward and Isolate. A row's context menu (right-click, or Shift+F10) has Show in Source,
Bring to Front, Send to Back, Rename…, Move By… and Move Into Group…; the last three each open a
small form under the list with its field ready to type, and Escape closes it. Rename… is off for
an object written without an id, such as a group or a drawn shape.
You need not change tools to reach a shape: with **Text**, point at a shape or picture and a thin
outline and the move cursor show it; press it and drag in the same movement, and its paint follows
the pointer, one Undo step. Click it and it is selected, its small grips shown: drag a grip, or
press the arrows to move it. Press Escape or click in the text and the caret is back. Inside an
unfilled shape you have not chosen, a click places the caret in the text there. Click text over a
background box and the caret goes there; hold Alt and click to choose the box behind the text.
Press Escape in a frame's text to select the frame, and Enter to type in it again.

With **Select**, the page shows text frames' dashed edges but nothing round a shape or picture
until you point at it; click it and a thin outline and its grips mark the choice. A line shows no
box: chosen, its end grips alone.
Click a frame on the page. Use **Bring to Front** on the action bar,
check its position in Layers and press Undo. The four order buttons and the Object menu
act on the same selection, even if a different row was selected first.

1. Select the Line and press **Send Backward** twice: it passes under the text, and in Source its line
   moves above the frames. Undo.
2. Select `headline-frame`, Ctrl-click `note-frame` and press **Group** (Ctrl+G): `\group{…}` wraps them,
   nothing repaints, and the new group is selected. On the page Shift+click (or Ctrl+click) adds
   a shape to the selection, or takes it out, as Ctrl-click does in Layers. **Ungroup** (Ctrl+Shift+G) takes it away. Right-click the Line and choose **Bring to
   Front**, then **Show in Source**: Source selects its declaration. Undo.
   Select the Line in Layers and press Ctrl+] to bring it one step forward. Ctrl+[ takes it
   back a step. Try Ctrl+Shift+] to bring it to the front, then Undo. If the browser keeps a
   key, use **Object**.
3. Select the Group. **Properties** opens on **Group**. Under **Effects**, set **Opacity**
   to `50` and press Enter. Both rectangles fade together. Undo. Right-click the Group's row,
   choose **Move By…**, type `1/4` in **Move ΔX (in)** and press **Move**. Both rectangles move a
   quarter inch right. Undo.
   On the page, press the pale panel where no text stands over it: the Group is chosen, one
   outline round both rectangles. Drag it a little: both move together, one Undo step. Undo.
   Double-click the small dark rectangle: it alone is chosen, and a drag moves it alone. Press
   Ctrl+Z, then Escape: the Group is chosen again.
4. Right-click `note-frame`, choose **Rename…**, type a new name and press **Rename**: the frame and the story's `through:`
   change together. **Delete** on the action bar removes the frame, and the `note` story keeps
   its text, unplaced. Undo both. Select the Line and Ctrl-click the Group, then press **Delete**
   on the action bar. Both rows go. One Undo restores both. Delete or Backspace also works on
   a focused, selected row.
5. A row's eye (**Hide**) and padlock (**Lock**), and **Isolate**, change only this workspace: Source and Undo do not change,
   and an exported proof holds everything.
6. Choose Page 3, `plate`, written inside the text of `field-notes`: it follows the page its place
   in the text falls on, and its mark paints over the `wash` decoration it names.

Rules: [\group](LANGUAGE.md#group), [the page tree](PUBLISHING.md#the-page-tree).

#### Document layers

Open **Document layers**: `\document(layers: [background, text, notes], default-layer: text)`
declares paint order by name, bottom first.

1. On page 1 the stamp is listed first in the paginate's `decorations:` yet paints above the
   text: its artwork's group is on `notes`. The paper grain, listed last, paints under everything
   on `background`.
2. **Layers**: each top-level row names its layer after its kind.
3. On the plate, in Source, swap the `background` group and the `notes` group: Problems locates
   the page's children out of the declared order. Undo.

Rules: [layers](LANGUAGE.md#layers-and-output), [Layers](PUBLISHING.md#layers).

#### Non-printing layers

Open **Non-printing layers**: `\document(…, non-printing: notes)` keeps the `notes` layer out of
output.

1. The yellow guide and the review note are on `notes`: the page shows them, and in **Pages →
   Layers** their rows are marked *non-printing*.
2. **File → Export…**, **Download PDF**: the wash and the body text are there; the guide and
   the note are not, nor in the PDF's text or tags.
3. **File → Document Settings**: under **Layers**, turn off **notes non-printing**:
   `non-printing:` leaves `\document`, and the next export prints the note. Undo.
4. In Source write `\ref(check-figures)` in the body frame's text: Problems locates it, since output
   has nothing there to refer to, and export waits until it goes. Undo.

Rules: [layers](LANGUAGE.md#layers-and-output).

### Frames and graphics

With **Select objects** (↖) in the tool palette, a click picks a frame, a shape, an image or a
group, and **Properties** shows its fields; **Edit text** (T) goes back to typing. Drawing a
frame, threading it and placing a picture are in the [Canvas walkthrough](#canvas-walkthrough).

Open **Publication stories (development)**: an article threaded through two frames of unequal
width, a caption and a note its Lua writes.

1. From the Properties menu (≡ at the tabs' end) choose **Advanced Publication**, choose
   `article` under **Story** and press **Show story**: the canvas shows that story alone. **Show all
   pages** shows every page again. **Story composer** there sets the chosen story's composer, one
   with no caret to reach included.
2. Click in the article: **Properties › Justification › Composer** reads Paragraph. Choose
   **Line**: the article breaks line by line, one Undo step. Undo.
3. With **Select objects** click the `lead` frame. Type `3.5in` in **Width** and press Enter: the
   frame widens and the article breaks again. Undo. In the selection toolbar set **W** to
   `3.25in`. **Width** in Properties follows. Undo returns both readings to `3in`.
   Set **Columns** in the toolbar to `2` and press Enter. Check the count in
   **Properties › Columns** and undo once. The toolbar also offers **Gutter**, **Inset**
   and **Vertical align**. Open **More controls** if the window is narrow.
   Drag the frame a little to the right and hold. Watch **X** change in both places.
   Press Escape before letting go. The frame and both readings return to their starting
   positions. Drag the bottom right corner instead, release and Undo once.
4. With it selected, press **Duplicate**: a frame like it joins the thread after it. **Delete**
   takes it away again, and the text runs on through the others.
5. The note's text comes from trusted Lua: it takes no caret.

Open **Blank publication (development)** to type into a frame whose story holds only
`\blankline`.

Rules: [\frame](LANGUAGE.md#frame), [\story](LANGUAGE.md#story),
[Pages, frames and objects](EDITOR_APP.md#pages-frames-and-objects).

#### Text in a frame

Open **Text in a frame**: the headline and the caption are written inside their own
`\frame(…){…}`; the article is a story running through the `left` and `right` frames.

1. Click the headline and type a word: only the headline's braces change in Source. Undo.
2. The caption's frame has no id, and takes typing the same way.
3. In Source delete `left,` from the left column's frame: it is refused at that frame, since a
   frame with no text of its own needs the id the story's `through:` list names. Undo.

Rules: [\frame](LANGUAGE.md#frame).

#### Frame alignment

Open **Frame alignment**: the blue card holds its title in its middle, the sand notice stands at
its foot, the framed times are spread down to theirs, and the guide's first capitals stand on its
top inset.

1. With **Select objects** click the card: **Vertical align** in Properties reads Center. Choose
   **Top**: the title rises to the card's top inset, and Source drops `vertical-align: center`.
   Choose **Bottom**: it sinks to the foot. Undo.
2. With **Edit text** type a sentence into the notice: its last line keeps its place at the foot
   and the lines above move up. Undo.
3. Select the guide and choose **Justify**: each column's lines spread down to the frame's foot.
   Undo.
4. With the guide selected, **First baseline** reads Cap height. Choose **Fixed** and type `24` in
   **Fixed at**: Source writes `first-baseline: 24pt` and each first line stands 24
   points below the inset. Undo.
5. The sand frame at the page's foot writes no height and `grow: up`: type a sentence into it and
   it grows up, its foot staying where it is. Undo.
6. In Source write `vertical-align: middle` on the card: Problems names the four alignments. Undo.
7. Draw a rectangle over the card's foot and choose **Text wrap › Around its box**: the title
   stands at the card's top, Problems names its `vertical-align`, and the rest of the page is as it
   was. Undo both.

Rules: [frame alignment](LANGUAGE.md#frame-alignment),
[auto-size frames](LANGUAGE.md#auto-size-frames).

#### Shaped frames

Open **Shaped frames**: the oval basin is a frame with `shape: \ellipse(…)`, and the quay below
it takes `shape: bay`, an outline declared with `\let`, in two columns. Their lines keep inside the
outlines.

1. With **Select objects** click the oval: **Shape** reads Ellipse. Choose **Rectangle**: Source
   writes `width:` and `height:` in place of the shape and the text takes the whole box. Undo.
2. Choose **bay**: the oval takes the quay's outline by name. Choose **slip**, a box with a notch
   cut down from its top: beside the notch each line runs from one side on into the other. Undo.
3. Drag the oval a little: its text keeps inside it where it now stands. Undo.
4. On the second page, the buoy is a shaped frame in a group turned 12 degrees: click into it with
   **Edit text** and type: the caret and the words turn with the oval. Undo.
5. The two tide seals are one artwork, `\seal`: an oval drawn, and a frame 2 mm inside it. In
   Source change the frame's `width: 44mm` to `36mm`: the lines of both seals narrow. Undo.

A shaped frame holds plain paragraphs: a footnote, a list or a table in it is refused.

Rules: [shaped frames](LANGUAGE.md#shaped-frames).

#### Text wrap

Open **Text wrap**: on the first page shapes, a cropped photograph, a lighthouse group and a
bollard, a use of an artwork, each push the two columns' lines aside.

The object chosen shows how text wraps it in the toolbar, in **Properties › Text wrap**, and under
**Text wrap** in the **Object** menu and a right click's: **None**, **Around its box**, **Around its
shape**, **Above and below** or **Jump to next column**. A choice it cannot take is grey and says
why. An object written in text has the same choices ([Anchored objects](#anchored-objects), step
21).

1. With **Select objects** click the sand harbour office. In the toolbar **Around its box** is
   pressed, with **Side** and **Gap** beside it. Press **Above and below**: the lines beside it go
   below it, Source writes `wrap: jump`, and **Side** goes, as no text stands beside it. Undo. Type
   `12` in **Gap**: the text stands further off. Undo.
2. Click the sand mooring post at the top of the first column: **Side** reads Both sides, so
   each line runs from its left on to its right. Choose **Larger side**: the lines keep to its
   wider side. Undo.
3. In **Properties › Text wrap** press the chain beside **Gap**: a field opens for each edge. Type
   `5mm` in **L**: only the lines on the post's left stand further off, and Source writes `wrap-gap:
   (top: 1.5mm, right: 1.5mm, bottom: 1.5mm, left: 5mm)`. Press the chain again: every side takes
   the top's gap, and Source reads `wrap-gap: 1.5mm` again.
4. Right-click the post and choose **Text wrap › None**: the lines run under it, and Source keeps
   none of its wrap's options. Undo.
5. Click the photograph and choose **Crop**: drag the window's left edge to the right. The lines
   beside it follow what shows, not the whole picture. Undo.
6. In **Layers** click the lighthouse's **Group** and choose **Above and below** under **Properties
   › Text wrap**. Undo. Select the bollard's row, choose **Side › Left** and Undo.
7. On page 3, click **tide (decoration)** in Layers. Change **Properties › Text wrap** to **Above
   and below**. Each tide notes page with that decoration changes. Undo.
8. On page 5 the star is a PNG with `wrap: outline`: the lines follow its points. Click it and
   choose **Around its box**: the lines keep to its square. Undo.
9. On page 1 select the **text** frame in **Layers**. Turn on **Properties › Text wrap › Ignore
   text wrap**. The frame uses its full columns and the lines run under the shapes. Turn it off
   to remove `wrap-ignore: true` from Source. Undo twice.

Not implemented: `wrap: outline` on a placed PDF or SVG, a line, a use of an artwork, a decoration
or anything under a clip or a mask; `wrap: bounds` wraps them.

Rules: [text wrap](LANGUAGE.md#text-wrap).

#### Text on a path

Open **Text on a path**: the greeting stands on the curve `harbour-arc`, each letter turned to
it; a second frame on the same arc reads it backwards on its other side; the tour runs round the
basin and along the quay.

1. With **Select objects** click the greeting: **Shape** reads Along harbour-arc. Set **Path
   side** to **Bottom**: the greeting turns over onto the curve's other side. Undo.
2. Set **Path align** to **Ascender**: the greeting hangs from the curve. Undo.
3. Click the quay's frame: **Path effect** reads Skew, its letters keeping their verticals
   vertical. Choose **Ribbon**, **Stair** or **Gravity** to stand them other ways. Undo.
4. With **Edit text** click before the greeting's W and type `Old `: the words move along the
   arc. Select three letters and press **Strike** (Ctrl+Shift+X): the line bends with them. Undo.
5. Type a word into the tour: the words move round the basin, along the quay and into the frame
   below.
6. In Source write `columns: 2` on the greeting: Problems says what a frame on a path takes. Undo.

Rules: [text on a path](LANGUAGE.md#text-on-a-path).

#### Shapes

Open **Shapes**: a sky that is a page-sized rectangle filled with a gradient, a sun, a panel, an
outlined ellipse, a line, a star and a wave drawn with `\path`, two leaves drawn from one outline
named with `\let`, a ring cut from a disc, two rectangles seen through a porthole, three quarters
of a disc and a curve drawn towards two points.

1. Choose **Draw ellipse** and drag on the page. In Source, `\ellipse(…)` gives the place and
   size in half-millimetre steps on the page rulers. A later drag keeps the call's unit. The
   ellipse takes one Undo step. With no paint written, it draws its default 1pt black outline.
   In Properties **Colour** reads `none`, and **Stroke** and its **Width** show `black` and `1` in
   grey, the values in force. **Draw rectangle** and **Draw line** work the same way.
   Choose **Select objects** and drag the ellipse by its side grip. Its outline follows
   the grip and **W** changes as you drag. Press Escape before letting go to cancel.
   Drag the middle instead, release and Undo once. Drag with **Draw line** from lower left to upper
   right: the line runs up as drawn, previewed as a line while you drag. Undo.
   Right-click the ellipse: it is selected and its menu offers **Duplicate**, **Delete**, the
   Object menu's order, turn and group commands it takes, and **Show in Source**. Choose
   **Duplicate**, then Undo. Right-click it again and press Escape: the arrows still nudge it.
2. With the new ellipse selected, choose **rust** from the list of **Colour** in Properties:
   Source writes `fill: rust`, and the ellipse is plain rust, its outline gone and
   **Stroke** reading `none`. Choose **None**, the list's first entry: `fill: rust` goes and the
   black outline is back. Where the shape's style gives a fill, None writes `fill: none` instead.
   Undo.
3. Click the star: Layers lists it as **Path**, and its row's **Show in Source** shows its `\path(…){…}` in Source.
   Drag it: only its `x:` and `y:` change, its segments staying as written. Undo.
4. In Source add `\close` after the wave's last `\to`: the wave closes back to its start. Undo.
   The disc's three quarters end in an arc, `radius: 8mm, long: true`: write
   `direction: counterclockwise` in place of `long: true`, and the quarter it lacked is drawn
   instead. Undo.
5. In Layers, under **Shapes and artwork**, type `petal` in **leaf**'s field. Before pressing
   **Rename**, drag the star a little: the name typed stays in its field. Undo the drag, and press
   **Rename**: the `\let` and both calls change, one Undo step, and the row is `petal`'s.
   **Convert to path** turns its outline into a plain `\path`, and the leaves look the same. Undo
   both.
6. Select the clipped group in Layers. **Properties › Fitting › Clip** offers `leaf` and `porthole`. Choose `leaf`: the
   rectangles show through a leaf. Undo.
7. Choose **File › New** and create a Blank document: its page is a paginate's, laid out from its
   text. Drag with **Draw rectangle** there: Source writes `\rectangle(anchor: free, x: …, y: …,
   …)` on a line of its own inside `\paginate(text){…}`, one Undo step, a shape that stands free
   beside its line ([anchored objects](LANGUAGE.md#anchored-objects)). Choose **Text**, click near
   the top left inside the margins and type a letter. Undo leaves the shape and the caret. Type a
   paragraph: it stands on the line after the shape's. Click before its first word and press
   Backspace: nothing goes, the shape neither. Press Enter there: an empty paragraph comes before the
   text, and the shape stays at the top. Undo. Then draw an ellipse
   over its second line: Source writes it just before that line's first word, its `x` and `y`
   the drag's start from that line's column edge and top. Type more text before it: the ellipse
   moves down with its line, in front of the text, which takes no room for it. Choose **Select
   objects** and hold the ellipse as you move it. The toolbar names the ellipse, the paint
   follows the pointer and **X** and **Y** change in both the toolbar and Properties. Escape cancels. Drag again
   within the same line and release to write the position. Drag its bottom right corner and
   watch **W** and **H** change. In the toolbar, enter `90pt` in **W** and press Enter.
   Check **Width** in Properties, then Undo. Choose **Text** and point at the ellipse's edge: a
   thin outline and the move cursor show; press there and drag, and the ellipse moves in the same
   press, the **Text** tool still chosen, one Undo step. Press Escape: the caret stands where the
   ellipse is written, and typing goes on there. Undo. Choose **Draw text frame** and drag there.
   A single notice names **Page › Add Page** and the source stays unchanged. Undo the two drags.
   The first Undo clears the notice.
   Choose the image tool, pick a PNG of your own and click beside the paragraph's second line:
   Source writes `\image("images/….png", anchor: free, x: …, y: …)` just before that line's first
   word, at its natural size, the picture selected with Properties open, one Undo step; it moves
   with its line as the ellipse does. Place the same file again: the second call names the same
   file. Undo both.
   Press Enter after the paragraph's last word, type a second paragraph, and drag the ellipse down
   onto its first line: its whole `\ellipse(…)` goes to a line of its own before that paragraph, its
   `x:` and `y:` written from there, one Undo step. Press Backspace before that paragraph's first
   word: the two paragraphs join, and the ellipse stays between them in Source. Undo both. Drag with
   **Draw line** down and right beside the paragraph, then with **Select objects** drag its end up
   level with its start: the line runs straight across, written `\group(anchor: free, …, width: …,
   height: …){\line(…)}`, the group sized to it as a straight line in text needs, one Undo step.
   Undo. Drag with **Draw line** from lower left to upper right beside the paragraph: the line runs
   up as drawn, written in such a group, one Undo step. Undo. Click in the paragraph's text and
   right-click: the text menu offers **Cut**, **Copy**, **Paste**, the formats, **Link…** and **Show
   in Source**; choose **Link…**, enter `https://example.com` and press Enter. Right-click in the
   link: **Edit Link…**, **Remove Link** and **Open Link** join the menu, as in **Insert** they can
   be chosen only there. Choose **Remove Link**: the text stays, the link goes. Undo. Right-click
   the ellipse: it is selected and its menu offers **Delete** and **Show in Source**, what an object
   in text takes. Press Escape: the menu closes, the ellipse still selected.
8. In **Layers**, **In text** lists the rectangle and the ellipse, each `· free`. Choose the
   rectangle: Properties shows its Anchor, X, Y, Width, Height, Fill and Stroke as Source writes
   them. Type `90pt` in **Width** and press Enter: only its `width:` changes, one Undo step. Press
   Tab at once and type: the keys go on into **Height** while the rectangle is read anew, and stay
   there, typed, when it is; press Escape to give them up. Choose another row, scroll the page away
   and press Ctrl+Z: the width goes back, and the rectangle is selected again, the page scrolled to
   it; Ctrl+Y does the same at `90pt`. Choose **Above, on lines of its own** in **Anchor**: its `x:`
   and `y:` go and a blank line parts it from the text, one Undo step; Undo brings back every byte.
   With the rectangle chosen, **Float** on the action bar is pressed: press it, and the rectangle
   goes back into its line, `anchor:`, `x:` and `y:` gone, one Undo step. Press **Float** again: the
   rectangle stays where it is painted, its call moved to the start of its line with `anchor: free`
   and the `x:` and `y:` that keep it there, one Undo step. Press Shift+F10 on its row and choose
   **Show in Source**: its whole `\rectangle(…)` is selected. Undo each step. Select the rectangle
   in **Layers** again and click **Delete** on the action bar. The rectangle goes. Undo restores it.

Rules: [\rectangle](LANGUAGE.md#rectangle), [\line](LANGUAGE.md#line),
[\path](LANGUAGE.md#path-move-to-close), [outlines](LANGUAGE.md#union-intersect-subtract).

#### Lines

Open **Lines**: every stroke is one kind of value, a paint, a line named with `\let`, or a record
of its parts. The boxes are stroked inside and outside their outline, the ellipse is dotted, the
zigzag ends in an arrow, and the caption's words are underlined, struck, overlined and outlined.

1. Select the dotted ellipse: Properties shows **Dash** Custom and **Cap** Round. Choose Dash
   **Dashed**: Source writes `dash: [3pt, 2pt]`. Undo.
2. Draw a line with **Draw line**, set its **Stroke width** to `0.5` and choose **End**
   **Arrow**: each is added to its stroke. Undo.
3. Select the inside-stroked box and choose **Position** **Outside**: the stroke moves outward.
   Undo.
4. The hairline's stroke controls are off, since its stroke is a line's name: in Source change
   `hairline` in the `\let` to `(paint: rust, width: 0.5pt)` and every hairline follows. Undo.
5. Choose **Type → Edit Style…**, pick `ruled` and choose **Through descenders** for
   **Underline**: the underline of "this copy" runs whole through the p and the y. Undo. Choose
   **Off**: `underline: none` takes the line away. Undo.
6. On the second page select the note's frame, choose **Edge** Left and **Edge stroke** rust: a
   rust left edge runs between the rounded corners' arcs. Undo.
7. In Properties' **Shared values**, change `beat` to `[1pt, 1pt]` and press **Change for all
   readers**: the leader is finely dashed. Undo.
8. The caption's last words are outlined and underlined, and the outline's rust runs round the
   underline too. In Source write `underline: (width: 0.08em)` for the `underline: true` there: a
   line with a width of its own is drawn as written, eight hundredths of the text's size. Undo.

Rules: [paint and lines](LANGUAGE.md#5-visual-composition), [\line](LANGUAGE.md#line).

#### Flow charts

Open **Flow chart**: boxes as large as their text, one group in a column and one in a row, and lines
that go from box to box. Its second page draws the tide in a figure and a straight line in the text.

1. With **Text** click in "Is a berth free?" and type a few words: the box grows, the boxes round it
   make room, and every line goes to where they now stand. Undo.
2. With **Select objects** double-click the line from "Send the pilot" to "Moor at the quay": a
   click chooses the whole chart, a double click what it presses there. Properties' **Line** section
   shows **From** `pilot`, **To** `moor` and **Route**. Drag its lower end onto "Anchor in the
   roads": Source writes `to: roads`. Drag that end to the left side of the same box, and it says
   `to: roads.left`. Undo both.
3. Drag the handle after the line's first turn up or down: Source writes `turn-at:`. In Properties
   type `3mm` in **Corner**: the turns are rounder. Undo both.
4. Press Enter with the line chosen, or double-click it, and type `Ready`: the line has a label. Drag
   the label along the line: Source writes `label-at:`. Choose **On the line** under **Label side**:
   the line stops on both sides of the words. Press **Remove Label**. Undo the steps.
5. Choose **Draw line**, press in "Moor at the quay" and release in "A ship calls the harbour
   office": an outline shows which boxes the line will join, and Source writes `\line(from: moor,
   to: calls)`. Released beside the boxes, the end stays at that place. A box without a name gets
   one. Choose **Right angles** under **Route**: the line goes round the boxes between them, on the
   right. Undo both.
6. Double-click "Send the pilot", which chooses its row, and again, which chooses the box. Delete
   it: the lines that went there end where it stood. Undo.
7. With the box chosen, **Automatic size** reads Width and height. Choose **None**: Source
   writes the `width:` and `height:` it has. Choose **Width and height** again and they go.
8. On the second page double-click "turns" above the first arrow: in text, a label is written in
   Source, and the caret goes there. Its **Route** and **Label side** are in Properties.

Rules: [lines between objects](LANGUAGE.md#lines-between-objects),
[lines with right angles](LANGUAGE.md#lines-with-right-angles),
[labels on lines](LANGUAGE.md#labels-on-lines), [auto-size frames](LANGUAGE.md#auto-size-frames).

#### Boxes

Open **Boxes**: `corner:` rounds a rectangle or a frame, one length or a record of the corners it
names, and a box's `stroke:` may be a record of its edges.

1. Select the sand box and enter `10` in **Radius**. Source writes
   `corner: 10pt`. Choose **Corners** Top right and type `0`: Source writes the record of the
   four corners, `top-right: 0pt`. Empty the field: that corner goes, leaving the other three.
   Undo all three.
2. Select the note's frame: choose **Fill** sand, **Stroke** ink and **Stroke width** `2`.
   Each is one edit of the `\frame`, and its text keeps its lines. Undo.
3. The two-tone card is clipped by `card`, a rounded rectangle named with `\let`: in Source change
   its `corner: 6mm` to `corner: (top-left: 6mm)` and the clip follows. Undo.
4. On the second page select the pull quote's frame, ruled above and below: choose **Edge** Left
   and **Edge stroke** rust. Source adds `left: rust` to its edges. Undo.
5. Select the stadium on the first page and press **Duplicate** (Ctrl+D): Source writes a copy a
   quarter inch right and down, `x: 64.35mm, y: 50.35mm`, its corner and stroke kept. Undo.
6. In Source write `corner: -2pt` on a rectangle: Problems says what a corner takes. Undo.

Rules: [\rectangle](LANGUAGE.md#rectangle), [\frame](LANGUAGE.md#frame).

#### Callouts

Open **Callouts**: a paragraph box is a style. `fill:`, `stroke:`, `corner:` and `inset:` on a
paragraph's style draw a box behind its text, and side by side paragraphs with the same box share
one. The long callout breaks to the next page, open where it breaks.

1. Choose **Type → Edit Style…** and pick `callout`. Type `6pt` in **Paragraph rules and box › Inset**
   and press Enter: every callout's lines narrow and move in. Undo.
2. Pick `ruled` and type `rust` in **Rule below**: its box gains a bottom edge. Undo.
3. Pick `tag` and type `column` in **Box width**: its box spans the column. Undo.
4. In Source write `corner: 2mm` into the `ruled` style: its rule turns down into the rounded
   corners. Undo.
5. Pick `callout` again and choose **Top** beside **Inset**: the field shows the top side's 3mm,
   written on this style. Type `6pt`: Source writes `inset: (top: 6pt, right: 3mm, bottom: 3mm,
   left: 3mm)` and only the callouts' first lines move down. Undo. In **Properties** a paragraph
   shows each side from the nearest writer: a side it writes is its own, the others the style's.

Rules: [the paragraph box](LANGUAGE.md#the-paragraph-box).

#### Transforms

Open **Transforms**: the title is scaled wider, a figure raised, a paragraph condensed, a phrase
taller and another slanted, with no change to the leading.

1. Click between the H and the a of `Harbour`: the caret stands between the wide letters.
2. The `condensed` paragraph holds more words on each line than at full width.
3. Choose **Type → Edit Style…**, pick `condensed` and type `70%` in **Horizontal scale**: the
   paragraph breaks again. Undo.
4. Pick `leaning` and type `-8deg` in **Slant**: the words lean back. Undo.

Rules: [character transforms](LANGUAGE.md#character-transforms).

#### Blend modes

Open **Blend modes**: each cell blends an orange disc into the river and a blue band in its own
mode.

1. In **Layers** select the group around the second cell's disc (its row shows a
   **blend** badge). In **Properties › Effects**, **Blend** reads Multiply.
2. Choose **Screen**: Source writes `blend: screen` and the disc lightens the picture. Choose
   **Normal**: `blend:` goes. Undo.
3. Export a PDF: each cell blends as the page shows it, the last inside its clipped group.

Rules: [\group](LANGUAGE.md#group).

#### Shadows and glows

Open **Shadows and glows**: a card casts a shadow, a photograph a softer one, a rose spot is
feathered, a badge and a word glow, and a star casts a shadow from its PNG's transparency.

1. In **Layers** select the card's group (a **shadow** badge). In **Properties**, the
   **Shadow** section is on and shows its colour, offset, blur and opacity.
2. Type `3mm` in its **Blur**: Source writes `blur: 3mm` and the shadow softens. Type `0`: a hard
   edge. Undo.
3. Select the badge's group, press the arrow of **Colour** under **Glow** and choose `dusk`: the
   glow shades from orange to violet. Turn **Glow** off: `glow:` goes. Undo.
4. Select the rose spot's group and type `6mm` in **Feather**: it fades over a wider edge. Undo.
5. In Source type `s` after `Glow` in the sign's story: the glow follows the new letter. Undo.
6. Export a PDF: the shadows, glows and feather are the pixels the page shows.

Rules: [\group](LANGUAGE.md#group).

#### Composition walkthrough

Open **Composition**: pictures of the river cropped, fitted and clipped by their groups, groups
with opacity, a mask and a skew, and two arranged groups.

1. On page 1 select the top river picture. The toolbar and **Properties › Image** show
   **160 ppi · Check size**. The four-inch picture keeps its effective resolution when cropped.
   In **Alternative text**, edit the description of the river bend and press Enter. **Shift+Enter**
   adds a line. Source changes just this picture. Select **Decorative image** to write `alt: ""`
   and omit the picture from PDF reading order. Undo twice to recover its description. Clearing
   the text or turning off **Decorative image** removes the option.
   Select the picture and choose **Duplicate** on the action bar. Check that the copy keeps the
   description and file. The original keeps its crop window. Undo and select the original again.
   Choose **Crop**. Drag inside the window to move the picture behind it. Drag the window's
   edge to change the group's box. Undo.
2. Select the middle row's right picture. **Cover** gives **177 ppi**. Choose **Fit › Contain**
   in the selection toolbar to see the whole picture at **284 ppi**. The lower of the two axes determines the colour.
   Below 200 ppi the reading turns amber, below 150 red. **Fit once** writes the picture's size and
   place, and nothing moves. Undo. In the toolbar choose **Replace…** and select
   `examples/resources/gradient.png`. The picture changes in the same box. Undo once.
   **Delete** takes the picture with the group that fits it. Undo.
3. **Hide** the round picture's group in Layers: the page changes, Source does not, and every
   export still has it.
4. On page 2 select the orange bar's group in **Layers**. **Properties › Transform › Skew X**
   reads `15`. Type `-10` and press Enter. The bar leans left. Set **Skew Y** to `1/2` and press
   Enter. Source keeps the X angle and adds `y: 0.5deg`. Undo twice. To remove the skew, clear
   both fields.
5. On page 5 select the row's group: **Arrange** reads Row. Choose **Column**: the shapes stand one
   above another. Undo.
6. Select the group below them, **Clip** outline: the lines crossing its two shapes show only
   inside them. Choose **None**: they run whole. Undo.

7. On page 1 choose the middle row's right picture itself in **Layers**. Under **Properties ›
   Transform**, click **Flip horizontal**. The river reflects inside its existing crop.
   **Scale X** reads `-100`. Undo.
8. On page 2 choose the blue square inside the translucent group. Set **Rotation** to
   `15` and press Enter. Only the square turns. Under **Effects**, set **Opacity** to `60`. In Source the
   square has a group of its own with both settings and a fixed center. Undo twice to recover
   the original group and both shapes.
   With **Select objects**, click the square on the page. Drag its top left corner inward.
   The opposite corner stays put. Undo. Hold Shift while dragging a side to keep a square,
   or Alt to resize around its center. Undo each change.
   Drag the round handle above it
   clockwise. The outline turns while you drag. Hold Shift to step by 15°, release and check
   the negative angle in **Properties › Transform**. Undo once. Try another drag and press
   Escape before releasing to cancel it.
   Select the square again. Choose **Object › Rotate Left 90°**, then **Flip Vertical** on the
   selection toolbar. **Properties › Transform** shows `90` and **Scale Y** reads `-100`.
   Undo twice.
9. On page 1 select the frame above the river, **crop-note**, in **Layers**. Turn on **Shadow**.
   Set its **Blur** to `2mm`. Under **Effects** choose **Multiply** for **Blend**. The frame
   keeps its text and gets one enclosing group. Undo three times.

The small red rectangle at the foot of page 1 is on a non-printing layer: the page shows it, and
no export does.

Not implemented: luminance masks. A picture's colours are not adjusted in place: page 3's brighter
river is a file of its own.

Rules: [5. Visual composition](LANGUAGE.md#5-visual-composition), [\group](LANGUAGE.md#group).

#### Native graphics

Open `examples/publishing-graphics.litryn` with **File → Open…**: a blue rectangle behind a
frame of text, and a line on the second page.

1. With **Select objects** click the rectangle: Properties shows its **Position and size**,
   **Colour** and **Stroke**. Type `3/4in` in **X** and press Enter: it moves, one Undo step.
   Type `#c04020` in **Colour**, or choose a swatch from its list: the fill changes, and Source
   writes `fill: #c04020`.
2. In **Layers** right-click it and choose **Bring to Front**: it paints over the text. Undo three
   times.
3. Click the line: its **Width** and **Height** are its run from its start, written as its `to:`,
   and may be negative; a line whose two ends meet is refused under the field.
4. With the rectangle tool drag a rectangle on page 2: it is drawn there with no id. **Delete**
   in Properties removes it. Undo.
5. Drag the rectangle past the page's left edge: its `x` is written negative, and the part off the
   page is drawn weaker on the grey pasteboard round it, its handles at full strength, where a press
   still selects it and a drag brings it back. With **Edit text** the page is cut at its edge, as an
   exported PDF keeps only what lies within the page and its bleed. A frame drags off the same way,
   and warns that text past the bleed is trimmed (4003). Undo.

Rules: [\rectangle](LANGUAGE.md#rectangle), [\line](LANGUAGE.md#line).

#### Swatches

Open **Swatches**: `\let` names the colours once, `harbour`, `rust`, `sand`, a tint and three
gradients, and shapes and text use them by name.

1. Properties' **Shared values** lists each colour with a chip of it and its value.
2. With **Select objects** click the rust marker and choose **sand** from the list of **Colour**
   in Properties: Source writes `fill: sand`. Undo.
3. Change `rust` to `#96281e` in Shared values and press **Change for all
   readers**: the marker, the tinted rule and the rust word follow. Undo.
4. Select the marker and choose **sky** from the same list: it is filled with the gradient. Undo.
   In Source change the sky's `angle: 90deg` to `0deg`: it runs left to right. Undo.
5. The heading's style `lead` is coloured `tide`, a gradient across its frame. Choose **Type →
   Edit Style…**, pick `lead` and type `dusk` in **Colour**: the heading runs from rust to sand.
   Undo.
6. Select the legend frame, choose **Edge** Top and **Edge stroke** dusk: its top edge runs from
   rust to sand. Undo.

Rules: [colours and paint](LANGUAGE.md#5-visual-composition),
[gradients and tints](LANGUAGE.md#linear-gradient-radial-gradient-tint).

#### Image and graphic handles

In a current **Show all pages** publication choose **Select objects**. Select an image,
rectangle, ellipse or line to populate its numeric properties. Drag inside its dashed box to
move it, or drag the corner handle to resize; for a line this changes its `to:`, and moving a
line changes only its `x` and `y`, its `to:` going with them.
A shape's stroke and round corners keep their width while it is resized.
Arrows move by 1/64 inch, with Shift 1/8 inch, and Alt+arrows resize. Each is written in the unit
the object uses, to a round step of it: 1pt, 0.5mm, 0.05cm or 0.01in. Escape cancels.
Return to **Edit text** for native text selection; guides disappear from that view.
Image handles retain its exact PNG; a group that fits an image is what moves it, so its handle
refuses and says so. All accepted object edits share
Undo with source and text; invalid line endpoints and stale gestures refuse visibly.

#### Anchored objects

Open **Anchored objects** from the example gallery. Figures, groups, an image and a table are
written in the text. Figure 1 and the table are anchored `above`: set on their own lines where
they are written, moving with their text. The slipway mark is anchored `bottom`: it stands at the
foot of the column where the line written after it, its anchor, falls. A figure with no caption,
the green post, is anchored `outside`: a margin note in the right margin beside the last
paragraph's first line; the amber flag, written after "a smaller mark", is a margin note standing
beside the line holding it, its artwork's use written directly, `\flag(anchor: outside, alt: …)`:
a use takes every anchor a group holding it does. The second page, "The outer harbour", is set in two columns: the fairway
buoy, a group with `span: all`, stands across both, centred, and Figure 4 stands in its
column. Figure 1 and the green post show their artworks written directly, `\buoy(alt: "…")`, at
their natural size, and Figure 3, the star, is a bare `\image` with its caption written first,
above it. The second paragraph of the first page holds
objects set in their lines (no `anchor`, or `anchor: inline`): a red can, a group with no `width`
or `height`, and a green cone, its artwork's use written directly, `\cone(alt: "Green cone")`,
each its artwork's own 3mm, a star image 9pt high, and a beacon 9mm high whose line grows to hold
it.

Choose **Select** and click the red can in Figure 1. Its solid outline marks the selection.
Properties shows its placement, size and alternative text. In **Layers › In text** choose the
same **Figure** and press Delete. The figure and its caption leave a blank paragraph. Undo
restores both. Return to the text tool for the steps below.

In a new document insert `One \ellipse(width: 3mm, height: 3mm) and another
\ellipse(width: 3mm, height: 3mm).` in the text in Source. With **Select**, click each ellipse.
Both show the same default black line in grey under **Stroke**.

To try the two keys beside a picture, replace the text inside a new paginate with
`One.`, a blank line, `\figure{\rectangle(width: 1in, height: 0.5in, fill: red)}`, another
blank line and `Two.`. On the page press Delete just after `One.`. The box appears and the
source stays unchanged. Escape cancels. Press Delete twice there, then Undo once.

1. Figure 1, the red can, is centred in its column, as every object on its own lines, at the top or
   at the bottom of a column is unless its `align:` says otherwise; the slipway mark, a `\group(width:,
   height:, anchor: bottom, align: end)` holding an artwork, stands at the column's foot, at its
   end; the tide table is centred. None of them takes a caret: the caret steps from the paragraph
   before an object to the one after it.
2. Click Figure 1 and open **Structure**: the form shows its size, alternative text, Anchor
   (Above, Top of column, Bottom of column, Outside margin and Inside margin; inline is listed as
   not implemented), Align (*Default* leaves it to the figure's style) and Span.
   Set Align to End and apply: the figure moves to the column's end, one Undo step, and Source
   reads `\figure(can, align: end)`. Undo. Set Anchor to Top of column and apply: the figure goes
   with its caption to the column's top, above the heading, and the text moves down below it, one
   Undo step; Source reads `\figure(can, anchor: top)`. Undo.
3. Click before "Marks in the channel" and press Enter a few times: every object moves down with
   its paragraph, the figure with its caption; one that no longer fits at the foot of the page
   goes over whole. The slipway mark stays at the foot of the first page until its anchor line
   ("The tide table…") goes on to the next page; then it stands at that page's foot. Undo.
4. In Source change the slipway mark's `anchor: bottom` to `anchor: top`: it goes to the
   column's top, above the heading. Undo. Click the green post in the right margin and open
   **Structure**: its Anchor reads Outside margin. Set it to Inside margin and apply: it moves to
   the left margin, beside the same line, one Undo step, and the text does not move. Undo. In
   Source make the post `width: 20mm`: it would leave the page, so it is left out, marked where it
   would stand and listed in Problems ("a margin note stands in its page's margin…"). Undo. Write `\image("resources/gradient.png", width: 1in, anchor:
   above)` on a line of its own: the picture stands on lines of its own, an inch wide and its
   height in proportion. Add `height: 1in`: refused at the image, "An image takes width or height to
   scale it, not both…". Undo twice. In Source change the amber flag's `anchor: outside` to
   `anchor: above`: refused at `\flag`, since an object on lines of its own has no text of its
   paragraph beside it on its line; put the flag on a line of its own and it stands between the
   paragraph's lines, at its natural size, as a `\group` holding it would. Undo twice.
5. Click just after the red can in the second paragraph: the caret stands at the can's right edge.
   Type "x": it goes into the text after the can. Undo. Press Backspace with the caret after the
   can: the whole `\group(…){\can}` command goes, the spaces round it staying, in one Undo
   step. Undo. Select from "keep" to "to port" across the can and press Delete: the can goes with
   the text. Undo. In Source write ` \group(width: 3mm, height: 3mm, alt: "Red can"){\can}` after
   "to hold it." at the end of that paragraph, click in its last line and press End: the caret
   stands after the can. Type "x": Source reads `{\can}x`, one Undo step. Undo twice.
6. Press Enter a few times before the heading: the beacon's tall line moves down with its
   paragraph; its box stays on the baseline. In Source change the beacon's `height: 9mm` to
   `height: 3mm`: its line is as tall as the others again.
7. On the second page click Figure 4 and open **Structure**: its Span reads Its column. Set it to
   All columns and apply: the figure and its caption stand across both columns, centred in their
   width, the text before it above them and the text after it below, one Undo step; Source reads
   `\figure(chart, span: all)`. Set it to Its column and apply: the option goes again. Undo twice. In
   Source write `span: 1` instead: refused where written, out of range; a span is all or 2 or more
   columns.
8. Natural sizes. In Source change the `can` artwork's rectangle to `width: 6mm, height: 6mm`: the
   red can in the second paragraph doubles and its line grows, with nothing in the paragraph
   edited. Undo. Remove the star's `height: 9pt`: it stands at its file's own size; write
   `width: 1in` instead: it scales in proportion. Undo twice. Write `\group(width: 3mm){\can}`
   anywhere in the text: refused at `3mm`, "A group's box is width and height together…". Undo.
   Click between two words of the second paragraph in Source and choose **Insert → Image…**.
   Choose `examples/resources/star.png`. Source writes `\image("resources/star.png")` at the caret.
   The page shows the star in its line at its natural size. Choose
   **Select** and click it: in Properties its Width and Height are empty. Type `1in` in Height:
   Source reads `\image("resources/star.png", height: 1in)`, and the star is scaled in proportion.
   Type `2in` in Width: `width: 2in` stands where the height stood, for one length sizes an image.
   Type `50%` there: the star is half its column wide, and follows the column when you change it.
   Write its Alternative text, then turn on **Decorative image**: `alt: ""`. Each is one Undo step;
   Undo until the image is gone.
9. Figure pictures written directly. Click at the end of the first paragraph in Source ("…along the
   wall.") and choose **Insert → Artwork Figure**: Source writes a `\figure` of `\buoy(alt: "")`
   and a caption after the paragraph, the first artwork the document declares at its natural size,
   and the page shows a new figure, one Undo step. Click it and open **Structure**: write its
   alternative text and apply, which Source writes as `\buoy(alt: "…")`; a Width scales the buoy in
   proportion. Undo until the figure is gone. Click Figure 3, the star: its Height reads `18pt`.
   Set it to `36pt` and apply: Source writes `height: 36pt` on the image and the star doubles in
   proportion, one Undo step; a Width given then takes the height's place (one length scales it).
   Undo twice. Export a PDF and read its tags (for example `pdfinfo -struct-text`): Figure 3's
   caption is read before its picture, as written, and the slipway mark and the fairway buoy,
   groups with `alt`, are figures too; an object in text with no `alt` is decoration.
10. Artwork uses in text. Click the green cone in the second paragraph: it is chosen, a thin
    outline round it. Press Escape: the caret stands just after it. Press Backspace: the whole
    `\cone(alt: "Green cone")` goes, one Undo step. Undo. Click in Source just before "starboard"
    and choose **Insert → Artwork in Text**: Source writes `\buoy()` at the caret, the first
    artwork the document declares, its `()` ending the name before the word, and the page shows it
    in its line at its natural size, its line as tall as the buoy, one Undo step. Undo. In Source
    write `\cone(anchor: above)` on a line of its own: the cone stands on lines of its own between
    the paragraphs, as a `\group` holding it would. Undo.
11. Paragraphs holding objects. Click in the second paragraph's text, between two words, and
   press Enter: the paragraph splits there, each object staying on its side of the break, one
   Undo step. Undo. Click just before the green cone and press Enter: the cone starts the new
   paragraph. Undo. Drag across that whole paragraph, right-click a style in the Styles dock and
   choose **Apply to Paragraph**: Source writes `\block(…){…}` round that paragraph alone, its
   objects inside, one Undo step. Undo. With the caret in it choose hyphenation Off in the
   inspector: Source writes the paragraph's own `\block(hyphenate: false){…}`. Undo. In a table's
   cell or a list's item holding an object the style is the cell's or the item's own `style:`
   option, as in any cell or item.
12. Shapes in text. The last paragraph of the first page ends with a perch,
   `\rectangle(width: 1.5mm, height: 5mm, y: 1mm, fill: ink)`, a shape written in its line: it is
   drawn as an artwork holding it alone would be, at its natural size, and its `y: 1mm` sinks it
   1mm below where its text places it. In Source change its `height: 5mm` to
   `height: 9mm`: its line grows. Undo. Click in Source just before "to port" in the second
   paragraph and choose **Insert → Shape in Text**: Source writes
   `\rectangle(width: 3mm, height: 3mm, fill: black)` at the caret and the page shows a black square
   in its line, one Undo step; change it to `\ellipse(…)`, give it `anchor: above` on a line of its
   own, or write it as a figure's picture, `\figure{\ellipse(width: 20mm, height: 10mm, fill:
   sand)}`. Undo. `x` and `y` nudge an object from where its text places it: make the perch's
   `y: 1mm` `y: 10mm` and it sinks below its line, while its line and every glyph stay where they
   were. Undo. A figure takes them too, its caption with its picture: make `\figure(light)`
   `\figure(light, x: 6mm)` and the leading light's caption and star move 6mm right together,
   the text after them where it was. Undo. A table too: give the tide table `x: -4mm, ` after its
   `\table(` and its rows and their text move 4mm left. Undo.
13. Objects in any text. On the second page the heading "The outer harbour" ends with a green
   cone, `\cone`, standing in the heading's line; the table's header row holds a red can, and the
   footnote at the foot of the second column a cone and a can, each in its line. Contents and
   running heads would read the heading's words alone. Click in Source just after "The outer" in
   the heading and choose **Insert → Shape in Text**: the heading's line shows a black square,
   one Undo step. Undo. A header row repeats with its objects wherever its table breaks: add rows
   to the table until it runs into the next column, and the can stands in each column's header.
14. Margin notes in their line. The amber flag, `\flag(anchor: outside, alt: "The small
   mark")`, is written straight after "a smaller mark" in its paragraph: it stands in the
   right margin beside the line holding that word, and no character of the line moves. In Source
   type "Past the old crane, the boat sheds and the long row of moorings by the wall. " before
   "Further in": "a smaller mark" goes down a line and the flag with it. Undo. Change its
   `anchor: outside` to `anchor: inside`: it stands in the left margin beside the same line. Undo.
   With the page caret just after the flag (between it and the space before "stands"), Backspace
   removes the whole `\flag(…)`, one Undo step. Undo. Write a note attached to the word it
   annotates, before a space or punctuation: spaces either side of it are set as written, its line
   breaks as without it, and a kern between the letters either side of it is not applied. Written
   first in its paragraph, or on lines of its own, a note stands beside the first line of the
   paragraph after it, as the green post does; a captionless `\figure(anchor: outside)` written
   after text of its paragraph stands in its line as the flag does. The rust ring round "The tide
   table", `\ellipse(anchor: free, …)`, stands from that line's column edge and top, moved by its
   `x` and `y`, in front of the text and taking no room. With **Select objects** drag it right:
   only its `x:` changes. Undo. Drag its upper left corner. The lower right stays fixed. Undo.
   Drag a side past the opposite side to put the ring on the other side. Undo. Hold Shift
   while dragging a corner to keep the proportions, or Alt to keep the center fixed.
   Release the mouse before the key and undo each drag.
   Type a sentence before "Further in": the ring moves down with its line. Undo. On the quay's
   page, the last line holds three free objects: a group drawing the can as it is, a group
   fitting the star into its box, and the post, an artwork's use. With **Select objects** drag
   each: only its `x:` and `y:` change. Drag the star's corner: its group's `width:` and `height:`
   change, `fit: contain` kept. Drag the can's corner: its group writes its new `width:` and
   `height:` and `fit: stretch`, the can stretched to the box. Drag the post's corner: it writes
   one `width:`, its height following. In **Layers › In text** each is listed; choose the post and set **Anchor** to **Top of its
   column**: it stands at the column's top, its `x:` and `y:` gone, one Undo step. Undo each.   Back on the first page, with **Select objects** press the green cone in its line and drag it
   right along that line: the text's caret goes at the press, the status bar tells what the cone
   takes, a blue drop caret shows the place in the text under the pointer, and on
   release `\cone(alt: "Green cone")` is written there, the space it stood between going with it,
   one Undo step. Release it over no text and it stays, the canvas line saying so. Undo.
15. Objects in their line in a tagged PDF. Open **Export…**, run the preflight and press
   **Download PDF**. With poppler, `pdfinfo -struct-text` lists the red can, the green cone,
   the star, the beacon and the amber flag each as a `Figure` read where it stands among its
   paragraph's words, with its `alt` as the description a screen reader speaks; an object in its
   line without `alt` (the perch) is its paragraph's content. Change the red can's
   `alt: "Red can"` to `alt: "Port can"` and download again: its Figure says "Port can". Undo.
16. Inputs in text. On the second page the amber cone, `\cone(tone: amber, alt: "Amber cone")`,
   gives its artwork's input in its line, as a use on a page does: the cone artwork's fill is its
   `tone` input, weed green unless a use gives another. In Source change `tone: amber` to
   `tone: rust`: that cone alone turns rust. Undo. An input sizing an artwork sizes its use there
   too: an artwork `\artwork(dot, inputs: (size: 3mm)){\rectangle(width: size, height: 3mm,
   fill: rust)}` used as `\dot(size: 9mm)` stands in its line 9mm wide. A value of the wrong kind,
   `\cone(tone: 2mm)`, is refused at it ("a colour is …"), an input the artwork lacks at its name,
   and a use of an artwork with a required input that gives none at the use. The same use made by
   Lua, `doc.place{'cone', tone = 'amber'}`, is drawn alike.
17. Text frames in text. The second page's last paragraph ends with the pilot's tag, `\tag`, an
   artwork holding a sand box and a text frame, `{… Page \page-number}`: its text is set in the
   tag where the use stands, and reads "Page 2", the page its line lands on. In Source type `r`
   after `{Page`: the tag reads "Pager 2", one Undo step. Undo. Paste paragraphs before "The outer
   harbour" until the tag's line goes on to a third page: it reads "Page 3". Undo. Write
   `\tag` inside the tag's own frame text: refused at it, "…where its text would repeat", as
   in a use's or a decoration's body.
18. Objects written in a list item. The pilot's steps at the end of the outer harbour are a
   numbered list; the blue pier light, `\figure(pier, anchor: outside)`, opens the first item on
   lines of its own: it stands in the right margin beside the item's first line, and the number 1
   stays with the item's text. Click the light: the figure form's **Anchor** reads Outside margin.
   Choose **Inside margin** and **Apply**: the light stands in the left margin beside the same
   line, the number still beside "Keep the pier light", one Undo step. Undo. An object at a
   column's top or bottom or in a margin stands in a list item, a note, a heading, a caption or a
   paragraph box as in a paragraph (a list item's object at the column's top leaves the item's
   number on its first line of text); a box paints around the text that stays in it.
20. Page options in text. The list's last item ends with a faded can, `\group(opacity: 40%,
   alt: "Faded can"){\can}`: a group in text takes the options it takes on a page, drawn as the
   same group in an artwork is and placed as that artwork's use. In Source add `shadow: black,`
   before `opacity`: the can gets its shadow in its line, one Undo step. Undo. Change
   `opacity: 40%` to `rotation: 90deg, origin: (x: 1.5mm, y: 1.5mm)`: the can turns about its
   centre. Undo. Write `\image("resources/leaflet.pdf", pdf-page: 2, width: 20mm)` in the item's
   text: the leaflet's second page stands in the line, 20mm wide, its height in that page's
   proportion. Undo.
21. Text around an object in text. The last page, "The quay", writes the mooring buoy in its
   text, `\mooring(anchor: top, align: end, wrap: bounds, wrap-gap: 2mm, alt: …)`: it stands at
   the top of the first column, at its end, and takes no room; the heading and the first lines
   keep to its left, 2mm from it, and the text runs across the whole column below it. Click it with
   **Select objects** and press **Above and below** in the toolbar: no line stands beside it and the
   text starts below it, one Undo step. Undo. Choose **Start** under **Align** in Properties: the
   buoy stands at the column's start and the lines keep to its right. Undo. Click the red can in its
   line on the first page: its wrap choices are grey, "In its line it wraps no text: choose another
   Anchor first." **Around its shape** is grey on the buoy too: text follows the shape of an object
   on a page only.

An object at the top or bottom is no float: when it and its anchor line do not fit in what is left
of a column, both go on to the next column and the column they leave stays short; one taller than
every column runs over its column's foot, a problem at the object. Not implemented: an object at the
top or bottom beside footnotes, a table's header or footer rows, split or spanning paragraphs, the
baseline grid or balanced columns (refused at the object), or written in a footnote or a table's
cell (refused at its `anchor`); a table anchored at the top or bottom. A margin note moves no text
(text yields to it only through its wrap, where its box meets a frame's columns); [inside and
outside](LANGUAGE.md#inside-outside) follow the page's side, without a `binding` a right page's. A
margin note takes no caption and no `align`; one written last in its text or its table cell, which
has no line to stand beside, takes its own line and is listed (3107).

### Images, fonts and files

#### JPEG images

Open **JPEG images** from the example gallery. A colour, a grey and a CMYK JPEG are placed as PNGs
are, each by its file and `sha256:`. The colour one carries an sRGB profile, as a camera's or a
phone's photo does; it paints as an untagged JPEG would. Under them, a photo stored on its side
and one in wider colours.

1. The harbour is 4in wide (`width: 4in`); the grey and CMYK copies below write no size and show
   at their natural size, 480 by 300 pixels at their JFIF density of 240 per inch: 2in by 1.25in.
2. The left one of the bottom pair is stored 300 by 480 pixels, as a phone stores a photo taken on
   its side, with an EXIF orientation asking for a quarter turn and an EXIF resolution of 240 per
   inch (no JFIF density). It stands upright at 2in by 1.25in, its natural size that of the
   picture as shown. Export the PDF: it stands upright there too.
3. The right one is in Adobe RGB's wider colours with that profile embedded. The screen shows it
   through the profile and the PDF carries the profile (`/ICCBased`) with the pixels, so it looks
   like the first harbour in both.
4. Choose the image tool, pick a JPEG of your own and click on the page: it lands at its natural
   size, upright. In Source, check the new path under `images/`. Its name has the full 64-digit
   SHA-256 digest followed by `.jpg`. One Undo removes the placement. A photo with any working
   colour profile (sRGB, Display P3, Adobe
   RGB), or with bytes after its image (a camera's trailer, a phone's second picture), is placed.
   One whose profile cannot be used (damaged, or a grey profile on a colour photo) is refused and
   nothing changes; the editor names why ("Image refused: This image's embedded colour profile
   cannot be used …").
5. Export the PDF: each JPEG is embedded as its exact bytes through its end-of-image marker (CMYK
   stays CMYK in the PDF; the screen shows the browser's conversion).
6. In Source change one digit of a `sha256:`: the image is refused where it is named. Undo.
7. Choose **File → Dependencies…**. Each image file is listed with its facts: format, pixels as
   shown, natural resolution, colour (sRGB, untagged, an embedded profile and its size), its EXIF
   orientation, how often it is placed and its lowest resolution as placed. The harbour at 4in
   wide prints at 120 pixels per inch: it is marked **Low resolution** (under 150), and Problems
   lists the same warning at its `\image`. Make it `width: 3in` and it is no longer low.
8. **Repair image…** Save the project (**File → Download Project**), then cut
   `resources/harbour.jpg` short in that project (as an interrupted copy leaves a file) and open
   it. The document opens and the rest of the page composes: the harbour is left out, a problem
   where it is named (Problems lists it), and Dependencies says its bytes changed on disk. **Accept the changed file** points its `sha256:` at the bytes held (one
   Undo step); the row then says **Refused: This image's file ends before its picture does**.
   Choose **Repair image…**: the dialog shows what the browser decodes, the missing part white
   and offered as a trim. **Save copy** saves a new JPEG under `images/` named by its digest and
   points the `\image` and its `sha256:` at it in one Undo step (a `width:` is written when the
   source gave no size and the copy's natural size differs). Keep Dependencies open and check
   the new file's placement count and resolution. The cut file stays in the project.
   A CMYK file's copy is RGB, as the dialog says. **Convert to PNG** makes a lossless copy instead.
9. Convert on place. Choose the image tool and pick a WebP, GIF, BMP or AVIF file: documents
   place none of these, so the editor offers **Convert to PNG**, showing what your browser decodes
   (a GIF's first frame). **Save copy**, then click on the page: the PNG copy lands at its natural
   size, stored under `images/` named by its digest, one Undo step. The dialog says it: the copy
   does not follow later edits of the original. Cancel places nothing.
10. Convert on Supply and Replace. In **File → Dependencies…**, **Replace from file…** on an
   image row (or **Supply file…** on a missing one) takes the same files: pick the BMP again and
   **Convert to PNG** opens as in step 9. **Save copy** stores the PNG under `images/` named by its
   digest and points every `\image` naming the replaced file, and its `sha256:`, at it in one
   Undo step; a missing `.png` file is supplied as the copy itself, at its own path.
11. Convert on Replace in Properties. Select a picture and press **Replace…** under **Image**:
   pick the BMP and **Convert to PNG** opens as in step 9; **Save copy** points the picture at the
   PNG copy in one Undo step, keeping its place and size, and **Cancel** changes nothing.

#### PNG forms

Open **PNG forms** from the example gallery. The same river is placed four ways, each 320 by 200
pixels at 160 per inch (its `pHYs`), so 2in by 1.25in: grey at 8 bits, a 216-colour palette,
16 bits per sample and interlaced (Adam7). Below them a star stored as a 16-entry palette whose
`tRNS` makes its corners clear over a blue square, and the river once more, its samples in linear
light, stated by a `gAMA` of 1.0.

1. Each paints as its pixels decode to 8-bit RGBA (16 bits rounded to 8); the screen shows the
   file's exact bytes, which the browser decodes.
2. The linear river looks like the others, not darker: the browser decodes it by its gamma, and
   the PDF states it as calibrated colour (`/CalRGB`, gamma 1) for the reader to do the same.
3. Choose the image tool, pick a PNG of your own in any of these forms (one with text or time
   chunks, a colour profile or an EXIF orientation too) and click on the page: it lands at its
   natural size, upright, one Undo step.
4. Pick an animated PNG, or one whose colour profile cannot be used: it is refused, nothing
   changes, and the editor names why ("Image refused: This image's embedded colour profile cannot
   be used …").
5. Export the PDF: each PNG is embedded as its decoded pixels, the star's transparency as its soft
   mask, a profile as `/ICCBased` beside them.

#### TIFF images

Open **TIFF images** from the example gallery. An RGB TIFF (LZW with a predictor), a CMYK TIFF of
16 bits a sample (ZIP) and a star with an alpha channel are placed as PNGs and JPEGs are, each by
its file and `sha256:`.

1. Both harbours write no size and show at their natural size from the TIFF's own resolution: 480
   by 300 pixels at 240 per inch and 320 by 200 at 160 per inch, each 2in by 1.25in. Browsers show
   no TIFF, so the page shows the engine's own PNG of each file, made once per file.
2. The star is clear around its points over the blue square: its alpha channel, as a PNG's is.
3. Choose the image tool, pick a TIFF of your own and click on the page: it lands at its natural
   size, upright if it states an orientation, its file stored under `images/` with a `.tif` name, one Undo step. Grey, RGB and
   CMYK at 8 or 16 bits, with alpha or without, uncompressed or LZW, ZIP or PackBits, in strips or
   tiles, are placed; a multi-page TIFF shows its first page.
4. Pick a TIFF a scanner saved with JPEG compression, or a fax-coded, palette or bilevel one: it
   is refused, nothing changes, and the editor names why and how to save it again ("Image refused:
   This TIFF holds JPEG-compressed data …").
5. Export the PDF: each TIFF's samples are embedded at their own depth, the CMYK harbour as
   `/DeviceCMYK` at 16 bits, so a press file prints its own inks, and the star's alpha as its soft
   mask.
6. Choose **File → Dependencies…**: each TIFF is listed with its format, pixels, resolution and
   colours (the 16-bit harbour's are CMYK). A refused TIFF offers **Replace from file…** but not
   **Convert to PNG**, since the browser cannot decode it.

#### PNG image placement

Open `examples/publishing-graphics.litryn` and explicitly enable evaluation.
Choose **Place PNG image** and pick `examples/resources/gradient.png`; choosing the file alone
changes nothing. Drag on page 1: the image is placed with the width you dragged, and has no id,
so the editor names it by its node, `#N`. Select it: Properties shows its **Position and size**,
**Fitting** and **Image**. A Width or a Height scales the image and the other follows its
proportions: typing one clears the other. With neither (both fields empty) it paints at its
natural size, its pixels at their stored resolution (72 per inch when the PNG states none); a box
of both is a group's. **Fit** (*Contain*, *Cover*, *Stretch*) and **Align** write the `fit` and
`content-align` of the group holding the image, wrapping it in a new group when none does, and the
picture stays selected; neither clips by itself, and selecting the group in Layers shows its clip in Properties. The **Crop**
tool drags that group's box as a window with `clip: bounds`, or moves the image behind it. **Fit
once** writes the fit as the image's own placement instead. **Replace…** places another file in
its place and size.
Choose a fit, press **Duplicate** on the action bar, then **Delete** on the copy, and Undo.
The source text, image mutations and native typing use one journal.

A PNG is read in every form (grey, palette, 16-bit, interlaced, with `tRNS`); an image has no fixed size limit. Unsupported
codecs and metadata and invalid placements refuse visibly, naming why. Images grant no text caret. A source-only save names each image's file by its
project path, not its bytes: keep the file beside the source, or reopen and supply it under
**File → Dependencies…** to repair a missing file without a source/history change. Project Save/Open is described below.

#### Placed PDF pages

Open **Placed PDF pages** from the example gallery. Three pages of two PDFs are placed whole, each
by its file and `sha256:`: a leaflet's front and back pages and its cover.

1. The preview draws each page as its box, crossed, with the file's name, the page and "placed PDF
   pages paint in PDF output only": no PDF is rendered in the editor. The front page shows at its
   natural size, its crop box of 288 by 180 points (4in by 2.5in); the back page (`pdf-page: 2`) is
   3in wide; the cover, turned a quarter by its own file and cropped, stands as it is shown, 3in
   high.
2. With **Select objects**, click the back page and choose **Duplicate**. Both copies show
   page 2. In Source, each has the same `pdf-page`, `pdf-box` and `sha256`. Undo once.
3. Export the PDF and open it: each page is there, its drawing, picture and lettering intact, the
   cover turned. Nothing of the leaflet is re-rendered; its pages are copied in.
3. In Source change the back page's `pdf-page: 2` to `pdf-page: 3`: the image is refused where it is
   named, "this PDF has fewer pages than pdf-page asks for". Undo. Add `pdf-box: media` to the cover:
   it shows its whole media box, with the 12-point margin its crop box cut away. Undo.
4. Choose the image tool, pick a PDF of your own and click on the page: its first page lands at its
   natural size, its file stored under `images/` with a `.pdf` name, one Undo step. A PDF that is encrypted or damaged, or whose first page has
   annotations, layers or a font it does not embed, is refused and nothing changes (the editor says
   the file was refused): flatten it or save it again with its fonts embedded. Where Source names
   such a file, or supplies it under **File → Dependencies…**, the image naming the page is refused
   with the reason in the problem list.

#### Placed SVG

Open **Placed SVG** from the example gallery. A compass rose drawn in SVG is placed twice, by its
file and `sha256:`; a cartouche under the large rose, a tide board, a banner and an arch, four
more SVGs, hold text.

1. The larger rose shows at its natural size, its `width` and `height` of 2 by 2 inches; the small
   one is placed 1in wide (`width: 1in`) and keeps its shape. Both are the editor's own paint, not
   the browser's: the radial gradient of the face, the needles turned by transforms, the sea
   clipped to the inner circle at 35% opacity and the dashed ring are what the PDF prints. The
   four small gold points are one path, `id="point"`, drawn three more times turned by `<use>`;
   a nested `<svg>` (a viewport with its own viewBox, clipped to it) and a `<symbol>` drawn by a
   `use` are read too, and a shape's lengths may be percentages of the viewport.
2. Select the small rose and drag a corner: it scales like any image, one Undo step. Undo.
   Select the large rose and choose the Crop tool: the whole drawing shows faintly behind the
   window, at the image's rectangle; drag the window's right edge in and the rose stays whole
   behind it while the page shows only what the window holds. Undo.
3. Export the PDF and open it: both roses are there, vector, the same as on the page.
4. The cartouche's words, "North Cape" and an italic "bearing true north", are text in its SVG
   (`font-family="'Tinos', serif"`): the document sets them in its own faces, the two `\font`
   declarations of Tinos at the top of Source, and the page and the PDF paint the same outlines.
   "North Cape" is underlined by `text-decoration="underline"`, at Tinos's own underline position
   and thickness, in the text's colour; "bearing true north" by a wave, `text-decoration:
   underline wavy` in its `style` (`double`, `dotted` and `dashed` lines and a
   `text-decoration-thickness` are read too; a decoration's colour is its text's fill, as SVG
   paints it). Zoom in on "Cape": the underline stops a little short of the p's descender either
   side and goes on after it, and the wave breaks round the g of "bearing", as a browser draws
   them (`text-decoration-skip-ink: auto`); give the drawing's `<text>` a `style` of
   `text-decoration-skip-ink: none` and each line is drawn whole.
   In Source, change the second `\font`'s family to `"Tinosx"`: Tinos then has no italic face, so
   the italic line has none, and the cartouche is refused at its `\image` with the reason in the
   problem list. Undo: it is set again.
   Beside it, the tide board's face is lit from its middle by a `<radialGradient>` in its box's
   units: on a box twice as wide as it is high the circle is an ellipse, as the browser draws it,
   and the PDF prints the same ellipse. Its port's name, "Kirkwall", is written once in its `defs` and set twice
   by `<tref>`, large and in italic, each at its own place and in its own style; both are the same
   word's outlines. "High water  12:40" between them is spread by `letter-spacing`, keeps its
   two spaces by `xml:space="preserve"` and is underlined in rust, though it is navy: the
   underline is the `text-decoration` of the `<g>` around it, drawn in that group's fill and face,
   as CSS hands a decoration down to the text inside.
   On the banner beside the small rose, each letter takes its own place, as a browser lays the
   file out: "HARBOUR"'s seven letters stand at a list of `x` values, each turned by a `rotate`
   list, white and outlined by a `stroke` drawn over those very outlines as a shape's stroke is; "swell from the west" rises and falls by a `dy` list; and "Pilot *on station* at dawn"
   goes on from run to run, its italic words a `<tspan>` with no `x` or `y` of its own, the whole
   line centred as one by `text-anchor`.
   Above the small rose, the arch's "PORT OF KIRKWALL" follows a curve: a `<textPath>` naming
   the arch's `<path>`, centred at half its length by `startOffset="50%"` and `text-anchor`,
   spaced out by `letter-spacing`, each letter turned onto the curve where its middle stands,
   under "SAFE HAVEN" spread to a width by `textLength` and shading from sea blue to sand by a
   `<linearGradient>` across the box of its letters; below it the motto is bent along
   the dashed rope (`method="stretch"`), its letters' outlines curving with it, and the line over
   it (`text-decoration="overline"`) bends with them, one ribbon along the rope. Select the arch
   and drag a corner: the drawing scales and its words keep to their curves, as the exported PDF
   shows them. Undo.
5. Choose the image tool, pick an SVG of your own and click on the page: it lands at its natural
   size, its file stored under `images/` with a `.svg` name, one Undo step. An SVG whose text names a family this document does not
   declare (or right-to-left text, or a character its face lacks), a script, an embedded picture,
   a filter or a mask, a style sheet or animation, or one that does not read, is refused and
   nothing changes (the editor says the file was refused): declare its font with `\font` or
   convert its text to outlines, flatten its effects and save it with presentation attributes.
   Where Source names such a file, or supplies it under **File → Dependencies…**, the image is
   refused with the reason in the problem list.
6. With a CMYK profile, a drawing's fills and strokes in exactly `#000` print as black ink alone
   (K100), as the page's text does, not as a four-colour black; a near black, or a gradient
   through black, stays as drawn: [Print-ready](#print-ready) step 1 shows it. Place an SVG of
   your own drawn in black, then under **Properties → Paper and output** press **Choose File…** and name an ICC
   file: Source writes `\document(cmyk-profile:)`, and its black prints so too.

#### Project files and fonts walkthrough

`examples/mixed-publication` is one publication with its whole closure beside it. From a fresh copy
of that directory, `litryn compile publication.litryn -o out.pdf` needs no other option.

1. Open **Mixed publication and its closure** from the Examples list and choose **File → Dependencies…**: each
   file has its path and identity. Opening `publication.litryn` by itself instead has none of them: the problem
   list locates the first missing file at the image or declaration needing it, and Dependencies offers **Supply file…**.
2. Replace `images/river.png` from a file. The cover and figure repaint and no story is recomposed.
3. Add `sha256: "..."` of some other bytes to `\image("images/river.png", ...)`. It is refused at that
   image until the digest is right or removed.
4. Choose **Add font files…** and pick one or more `.ttf`, `.otf` or `.ttc` files, say `dependencies/fonts/tinos/Tinos-Regular.ttf`
   and `Tinos-Bold.ttf`. Each is copied under `fonts/` and declared by one `\font` as the file describes itself
   (`\font("Tinos", file: "fonts/Tinos-Bold.ttf", font-weight: 700)`), all in one Undo step, and the family joins the
   font-family suggestions in Edit Style. In Chrome or Edge, **Add fonts from this computer…** asks once for the
   browser's permission, lists the installed families, and **Add family** does the same with every face of the
   one chosen; elsewhere the file chooser is the way. A `.ttc` collection is copied once and declares every face
   it holds with its `index:` ([Font collection](#font-collection)). A family without a face the text needs is
   refused, located, rather than synthesized.
5. Each font file's row says what its licence limits ([Embedding](LANGUAGE.md#fonts)): a face that restricts
   embedding makes **Export → Download PDF** refuse with the reason at its `\font` and **Show in Source**; one
   licensed for preview and print exports, and **Download project** names it with warning 4065.
   If you hold a licence that allows embedding the restricted file, choose **I have a licence that allows
   embedding FILE…** under the reason and confirm what you assert: the export runs again and writes the PDF. The
   decision is this computer's, by the file's SHA-256, and never enters the document or a project; its row in
   Dependencies reads "Restricted — embedding licensed on this computer", and **Withdraw** makes export refuse
   again. `litryn compile --embedding-licensed SHA256` decides the same for one run.
6. **Download project**, then compile the `.litryn-project`: byte-identical PDF to the directory.

#### Save a project with its image files

Use the matching native or browser-owned build with the pinned **Tinos** family
and all four bundled Tinos faces. Open `examples/publishing-graphics.litryn`, trust
it, and place `examples/resources/gradient.png` using the image controls above.
Press **Download project**. The `.litryn-project` file contains exact source, the placed PNG at
the path its image names (`images/…png`), the licensed fonts and the declared layout profile. Ordinary
**Download Source** remains source-only. A download is an exported copy, not an
acknowledgement that an OS-linked file was saved.

Open the downloaded project through the existing **Open** control. The source and its files, at
their paths, open together as a new untrusted document with empty history.
Grant trust explicitly; the same native placement becomes current. Type in the
native text frame and Undo to verify that the reopened document has its own journal.
Saving an invalid but admitted source does not require a successful preview.

A mismatched profile or an incomplete project refuses before replacing the current document, and
so does a file the editor cannot use (bytes that are no usable PNG): the message names the file
and the current document stays exactly as it was. After structurally valid project
validation, **Download exact source from refused project** offers a separate source
file; it does not migrate the profile, discard wrappers or enable evaluation.
The profile currently requires the pinned providers/static Tinos family. Custom
host fonts retain normal source Save/Open but are not this portable profile.
The project transport has no size bound of its own.
For browser recovery, enable **Keep local recovery copies for this tab** after
placing the image. Wait for a row labelled **checkpoint with files and matching
profile**, reload, then Restore and grant trust again. The exact image, at its path, and native
text return with a fresh journal. If the profile/files cannot be read, the row says
**source-only**. If the editor refuses one of the copy's files, Restore names it, keeps the current
document and offers to restore the exact source only.
Restore then asks for explicit source-only confirmation. Download recovery copy
always downloads exact source; use Download project for a complete file package.

The canonical version-control form is an unpacked directory of those exact entries.
On Linux, use new destinations (existing files/directories are refused):

```sh
node tools/project.mjs unpack Publication.litryn-project publication
node tools/project.mjs pack publication Copy.litryn-project
node tools/project.mjs extract-source Copy.litryn-project Exact.litryn
```

The tool does not run Lua, compose, fetch resources or claim that a project is
complete when entries are missing. It verifies manifest byte identities; editing
canonical entries requires corresponding identity metadata updates, rather than
silently accepting a corrupted transfer. `.git` metadata is never packed. If a
filesystem error interrupts unpacking, inspect the newly created directory; its
manifest is published last and no existing project is overwritten or deleted.

#### Books: a document in several files

Open **A book in three files**: `book.litryn` sets the document, its styles and two opening pages,
and `\include("chapters/one.litryn")` and `\include("chapters/two.litryn")` splice each chapter's
pages after them.

1. Page through: the headings are numbered 1 to 4 across both chapters, the contents lists them
   with their pages, and the opening reads "chapter 1 on page 2". Click in the opening's text and
   type: it is the main file's. A chapter's text takes no caret here, since it is another file's.
2. In Source swap the two `\include` lines: the chapters change places, and their numbers, the
   contents and the references follow. Undo.
3. Choose **File → Dependencies…** and **Open within the book** on `chapters/one.litryn`: the
   chapter opens with its own Source and Undo, and its preview is still the whole book. Change
   "The weir" to "The old weir": the book's contents follow.
4. In the **Outline**, click "The old weir", type `old-weir` in **Id** and press **Rename id**: the
   chapter's heading and the main file's two references change together, one Undo step.
5. Write `\paginate(opening){x}` at the chapter's end: the book refuses, located at the chapter's
   `\include`, since `opening` is the main file's paginate (`litryn compile book.litryn` prints
   `chapters/one.litryn:…: pages, frames, shapes, pictures, groups, stories, text flows, headings,
   figures, equations and tables share one namespace of ids…`). Undo.
6. In **File → Dependencies…** choose **Back to book**: the book opens with the chapter's new
   bytes, and its contents read "The old weir".
7. Open `chapters/two.litryn` within the book. Before "Twice a day" in Source, insert
   `\rectangle(width: 20mm, height: 8mm, fill: gray)` and a space. Choose **Back to book**.
   With **Select objects** click the rectangle. Properties names `chapters/two.litryn`.
   Press Delete. The rectangle stays in place. The notice tells you which file to open to
   change it.

Rules: [\include](LANGUAGE.md#include), [Books](LANGUAGE.md#books-included-files),
[editing a book](EDITOR_APP.md#lifecycle-and-project-files). Not implemented: composing a book
incrementally; each change composes every file again.

#### Review a change with a document client

1. Make a working copy of [the workshop notice](../examples/review.litryn) and open it
   in the editor. Read the opening hours. On the command line, try `litryn lookup heading level`
   and `litryn compile --check review.litryn` in the folder containing the copy.
2. In your MCP client, choose `litryn` as the program with arguments `mcp` and the absolute path
   to the copy. Ask it to read the opening hours and change “Open Monday” to “Open Tuesday”.
   Have it use only the [document tools](PUBLISHING_SDK.md#document-tools), starting with
   `lookup` without a name for the language card and command list. Have it call `outline`.
   The example has a printed title, so `hasTitle` is true. A new draft gets a printed title
   or `title:` on `\document`. When editing a file without either, the AI should tell you and
   leave the file untitled.
3. Ask the client to use `check` and then `page` for page 1. Compare the old and new words on
   line 8 and open the temporary PDF yourself. The file on disk still says Monday. The first
   three lines of the question show the change, which PDF pages changed and how many Litryn
   showed the AI. Below that, each passage shows up to 20 lines
   and says how many are missing. For the whole comparison, open `review.txt` beside the PDF
   before you answer. Both files disappear after the decision.
4. In a client that shows forms, choose “Don't write”. Reopen the copy and check that it
   still says Monday. Ask for the change again and choose “Write”. Only the day should have
   changed. Your client may ask separately for permission to run `suggest`. If it automatically
   declines forms, the file stays unchanged. In a client without forms, use its own permission
   question.

The optional viewer needs `pdftoppm` with PNG support on the server's `PATH`. It sends a
picture of the requested page to the client. A remote AI can receive that picture. Without
the viewer the question says “The AI was shown no pages”. You can still review the PDF
yourself and accept or decline. If you ask for another check, have the client send all edits
against the saved text again.

This uses an external client. There is no chat window in the editor. To try the examples
below, replace `/work/review.litryn` with the absolute path to your copy. Give each client
only the server for that copy.

In [Claude Code](https://code.claude.com/docs/en/mcp), use an interactive session.
The following command gives the six tools permission for that session. Litryn still asks
before writing.

```sh
claude --strict-mcp-config --mcp-config '{"mcpServers":{"litryn":{"command":"litryn","args":["mcp","/work/review.litryn"]}}}' --allowedTools mcp__litryn
```

Claude Code may show just the first three lines and cut each at the edge of the window.
Open the choice with the right arrow, select your answer with Space, then choose Accept.
Choosing “Don't write” and then Accept leaves the file alone.

For [Codex](https://developers.openai.com/codex/config-reference/) with full access, put
`approval_policy` at the top level of `config.toml`. This keeps MCP questions on while
turning off sandbox and rule prompts. Set `default_tools_approval_mode` just for the Litryn
server to avoid a separate permission question for each tool.

```toml
approval_policy = { granular = { sandbox_approval = false, rules = false, mcp_elicitations = true } }

[mcp_servers.litryn]
command = "litryn"
args = ["mcp", "/work/review.litryn"]
default_tools_approval_mode = "approve"
```

Codex can hide the lower lines of a long question without warning. Enlarge the window to
see both choices. With `approval_policy = "never"` the form can be declined automatically.

In [OpenCode](https://opencode.ai/docs/mcp-servers/), turn Code Mode off for this server in
`opencode.json` so that each Litryn tool appears directly.

```json
{
  "mcp": {
    "litryn": {
      "type": "local",
      "command": ["litryn", "mcp", "/work/review.litryn"],
      "codemode": false
    }
  }
}
```

For a document you trust, add `--evaluate` after its path to run Lua once on opening.
Checks never run Lua. They reuse the opening results. Add any new declaration or call
yourself before starting `litryn mcp FILE --evaluate`.

#### Your own code editor

`litryn lsp` shows a document's problems, what mends them and its outline in a code editor, and
offers what can be written at the cursor, for files you write there.
In Neovim 0.11 or newer, with `litryn` on the `PATH`, put this in `init.lua`:

```lua
vim.filetype.add({ extension = { litryn = 'litryn' } })
vim.lsp.config('litryn', {
    cmd = { 'litryn', 'lsp' },
    filetypes = { 'litryn' },
    root_markers = { '.git' },
})
vim.lsp.enable('litryn')
```

1. Open `examples/book/chapters/one.litryn` there: nothing is marked, since the chapter is read as
   part of `examples/book/book.litryn`.
2. In its first paragraph write `\strng{soft}`: it is underlined, and Ctrl+W d on it shows "no
   command has this name: …; did you mean `\strong`?". Press g r a on it and choose
   **Use \strong**, or add the `o`: the mark goes.
3. Write `See \ref(brook).`: no heading has that id. `\ref(tide)` names one of the other chapter
   and is right.
4. Press g O: the outline lists the paginate and its headings; Enter goes to one.
5. On a line of its own in the text type `\` and press Ctrl+X Ctrl+O: the commands that can stand
   there are listed, each with what it does. Write `\contents(` and press it again: now it is that
   command's options, and after `page-numbers: ` it is `true` and `false`.
6. Press Ctrl+S inside the parentheses: the call shows, with what the option at the cursor takes and
   what it is when you leave it out.
7. Write `\ref(` and press Ctrl+X Ctrl+O: the ids of the whole book, `tide` among them.
8. Back in Normal mode press K on a command, an option or an id: it says what it is. Press Ctrl+] on
   `tide`: the other chapter opens at that heading. Ctrl+T goes back.
9. Type `:setlocal foldmethod=expr foldexpr=v:lua.vim.lsp.foldexpr()`, then z M: the comment, the
   paginate and the text under each heading fold away; z R opens them.

In Helix, put this in `~/.config/helix/languages.toml`. Space d lists the problems, Space s the
outline, Space k says what the name at the cursor is, g d goes to where it is declared, and Space a
offers what mends a problem.

```toml
[language-server.litryn]
command = "litryn"
args = ["lsp"]

[[language]]
name = "litryn"
scope = "source.litryn"
file-types = ["litryn"]
language-servers = ["litryn"]
```

In Emacs 29 or newer, put this in `init.el`. From version 30 Emacs marks problems only in folders you
say you trust, here `~/writing`. M-x `flymake-show-buffer-diagnostics` lists them, M-g i goes to a
heading, M-. to where a name is declared, C-M-i completes, and M-x `eglot-code-actions` offers what
mends a problem.

```lisp
(define-derived-mode litryn-mode text-mode "Litryn")
(add-to-list 'auto-mode-alist '("\\.litryn\\'" . litryn-mode))
(add-hook 'litryn-mode-hook #'eglot-ensure)
(with-eval-after-load 'eglot
  (add-to-list 'eglot-server-programs '(litryn-mode "litryn" "lsp")))
(setq trusted-content '("~/writing/"))
```

VS Code 1.91 or newer needs the extension in `editors/vscode`, which you build with Node.js:

```sh
cd editors/vscode
npm ci
npm run build
code --install-extension litryn.vsix
```

1. Open the folder `examples/book` there and in it `chapters/one.litryn`: commands, options and
   comments have their colours, and nothing is marked.
2. Write `\strng{soft}` in a paragraph: it is underlined. With the cursor on it press Ctrl+. and
   choose **Use \strong**.
3. Type `\` on a line of its own: the commands that can stand there are listed. After `\ref(` the
   ids of the whole book are.
4. Hold the pointer over a command to read what it is, and press F12 on `tide`: the other chapter
   opens at that heading. Ctrl+Shift+O lists the outline.

If `litryn` is not on the `PATH`, give its whole path in the setting `litryn.path`; the server
starts anew. `litryn.main` names a document's main file where more than one uses the chapter.

Rules and limits: [Language server](PUBLISHING_SDK.md#language-server).

#### Shared values walkthrough

Open **Shared values**: its frames, rule and columns read the values its `\let`s declare, and
**Properties › Shared values** lists each with its result.

1. With **Select objects**, click the left frame: Properties says which of its fields read a
   value, such as `x reads margin = 0.75in`.
2. Drag the frame: it stays, and the editor asks, since its `x` reads `margin`. **Keep the
   relationship** leaves the source alone; **Use fixed values and apply** writes the field's
   value, then the move, two Undo steps. If you change the document while the prompt is open,
   the prompt closes. Drag again on the updated page.
3. Under **Shared values**, change `margin` to `1in` and choose **Change for all readers**: both
   frames, the rule and both column widths follow, one Undo step.
4. In Source change one frame's `\lines(13)` to `\lines(16)`: it grows by three lines of 22pt.
   `\lines` is a value function, computed with no Lua to trust.
5. Change `edition` to `"Third printing"` and choose **Change for all readers**: the right
   story's last sentence follows.
6. Click in **Two columns from one set of numbers.**: **Size**, **Leading** and **Space after**
   show a link mark, each reading a shared value. Type `0.125in` in **Space after**, press Enter
   and choose **Change for All Readers**: Source writes `\let(gutter: 0.125in)`, and the space
   under the heading and the gap between the columns both narrow. Undo.

Rules: [\let](LANGUAGE.md#let), [\command](LANGUAGE.md#command).

#### House style: a shared library

Open **House style: report**: its body style, its note command, colours and values come from
`styles/house.litryn` through the qualifier `house`. **House style: letter** uses the same file as
`office`.

1. **File → Dependencies…** lists `house`, its path, **Ready**, the styles and commands it
   declares, and that it contains Lua.
2. Press **Edit**, change `font-size: 11pt` in `body` to `13pt` and press **Apply to this
   library**: the report's text grows, while its Source and Undo stay as they were. **Undo
   library change** takes it back.
3. **Edit** again: change `"Autumn edition"` to `"Winter issue"` and `m: 60%` in `rust` to
   `m: 30%`, and apply: the kicker reads "Winter issue", and every rust colour changes.
4. In the **Styles** dock, `house.body` and the library's other styles stand marked **house
   library, read-only**: they apply as the document's own do, and **Type → Edit Style…** shows
   them read-only. To change one for this document alone, click in a paragraph with it and choose
   **New Style from Selection…** in Properties' **Style Actions**: the document gets a style of its
   own, based on the library's. Try it on the paragraph about callout boxes and name the style
   `Note`. In Edit Style, Size names `house.body`, the library style that supplies it through
   `house.callout`. Enter `12pt` for Size. Its mark now says “Written on this style”.
   Close Edit Style and undo twice to return to the original paragraph.
5. **Open in Source** on `house` opens the library in its own session, with its own Source and
   Undo, the preview still the report. Change `font-size: 11pt` in `body` to `16pt`: the report's
   text grows. **Back to document** returns to the report with the library as it now is.
6. In the report's Source type `\house.`: the library's commands complete, and nothing runs.
   Change `\house.note` to `\note`: Problems says no command has that name. Undo.
7. **File → Download Project**, then **File → Open…** it: the library returns with its exact
   bytes, and none of its Lua has run. **What it runs…** over the page opens **File →
   Dependencies…**, which names the files that hold Lua, says what trusting them covers and what
   ends it, and has **Trust and run this document** beside it.

Rules: [\use](LANGUAGE.md#use), [Project-local libraries](LANGUAGE.md#project-local-libraries),
[Library sessions](EDITOR_APP.md#library-sessions). A library cannot `\use` another, and its
styles and artworks are edited in the library.

### Problems, output and scripts

#### Problems walkthrough

Open **Problems**: a call to no command, `\hilight`, and an `\emph` whose closing brace is missing
stand in where they are, their own bytes boxed in red, and the rest of the page composes.

1. The status bar counts 2 problems; click it for the list: all there are, as they stand in the
   source, warnings last. Each says what it is about and on which line, what is wrong, and what the
   page shows until it is repaired: `\hilight`, "On the page stands its source, as it is written."
   Click the mark on `\hilight`: it says the same. Point at it in Source: it says what is wrong.
   Type a word before it: its marks move with the text, and the list follows once you pause. In the
   list choose **Remove the command and keep its text**: the marks go, one Undo step. Undo. A close
   name is offered too: write `\strogn` and its mark offers **Use \strong**.
2. Choose **File → Export…**, **Download PDF**: it says "This document has 2 problems.",
   and lists them the same way, each with **Show in Source**. **Show problems** opens the list;
   **Export anyway** writes the PDF as the page composes, with no mark.
3. Triple-click "The harbour opens at six", press Delete, then Enter on the empty line: the status
   bar says the text next to it has a problem, the `\emph` left open, and nothing changes. Undo.
4. In Source delete `\hilight{` and its `}`, and type `}` after "inland markets": the problems
   go, and Export no longer asks.
5. Change `size: a6` in the paginate to `size: a9`: Problems locates the name, and the pages take
   the default size. Undo.
6. After the paginate write `\page(width: 4in, height: 3in){\ellipse(x: 1in, y: 1in, width: 2in,
   fill: black)}`: the ellipse has no height, so a small red square stands in at its place. Add
   `height: 1in` and the ellipse is drawn. Write `\image("images/gull.png", x: 1in, y: 1in,
   width: 1in)` in that page instead: no such file is in the project, so it stands in the same
   way, and **File → Dependencies…** lists it as missing with **Supply file…**.
7. Give the heading an id, `\heading(log-title)`, and type `See \ref(log-title).` at a
   paragraph's end: the heading has no number, so the reference reads `?`, and its mark offers
   **Number this one**, **Number all level 1 headings** and **Show its title instead**.
8. Type 😀 at a paragraph's end: no font here holds it, so a box stands there, marked. In Source add
   `font-family: "Garamond"` to `\document`: no family here has that name, so the text stays set in
   Tinos, and Problems lists the family once, at that option. Write `"EB Garamond"`, a family of the
   release, and the text is set in it.
9. In Source write `\frame(side, width: 2in, height: 1in)` on a line of its own between two
   paragraphs: a text holds no frame, so it stands as it is written, and Problems says that `\frame`
   belongs on a page, not in `\paginate`. Every built-in command says where it belongs. Undo.

At the command line, `litryn compile problems.litryn` names both problems and writes nothing;
`--allow-problems` writes the document as it composes.

Rules: [Problems and their stand-ins](LANGUAGE.md#problems-and-their-stand-ins).

#### Kept bytes walkthrough

Open **Kept bytes**: the menu was saved by an older program in Latin-1, so each `é` of "café" is
the one byte E9, which is not UTF-8, and a NUL byte follows the price. The editor opens it as it
is: on the page each E9 and the NUL show as a replacement character boxed in red, and the status bar
counts 3 problems.

1. Open Source (Ctrl+`): each E9 is a small box reading `E9`, and the NUL one reading `00`. Point
   at one: its tooltip says the file keeps these bytes exactly. Move the caret across a box with
   the arrow keys: it is one stop.
2. On the page, put the caret after the replacement character in the heading and press
   Backspace: the byte goes, one Undo step. Type `é`: the heading reads "Harbour café", and one
   problem goes.
3. In Source, put the caret after the box in "caf" of the first paragraph, press Backspace and
   type `é`: that problem goes too. The box after `6.50` is still there, and its problem with it.
4. **File → Save** (or **Download Source**): the NUL byte is saved as it was, and so is every
   byte you did not change.

At the command line, `litryn compile kept-bytes.litryn` names the three at their line and column and
suggests `é` for each E9.

Rules: [Bytes are authority](EDITING.md#bytes-are-authority),
[Source projection](EDITOR_APP.md#source-projection).

#### Warnings walkthrough

Open **Shapes**. A warning never stops the page or its export.

1. In Source write `\style(spare, font-size: 14pt)` on the first line: Problems counts a warning,
   "No text uses this style…", and Source underlines the declaration with dots.
2. Inside the page write `\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)`: a second warning
   says the shape paints nothing. Export still writes the PDF. Undo both.
3. Open **Fit-aware prose**, one long word repeated in a justified paragraph that does not
   hyphenate: Problems warns that the paragraph sets lines beyond its tolerance, and choosing the
   warning selects the first such line. Delete words until the paragraph is one line: the warning
   goes.
4. Undo, and write `margin: (right: 3.8in, left: 3.8in)`: the column is narrower than the word, and
   Problems warns that the line runs past the space it has. Export still writes the PDF. Undo.

`litryn compile` prints each warning as `FILE:LINE:COL: warning: …` and writes the document.

Rules: [Rules](LANGUAGE.md#12-rules),
[tolerance](PARAGRAPH_OPTIMIZATION.md#tolerance-passes).

#### Print colour

Open **Print colour**: `harbour` is a CMYK colour, `sea-ink` a spot ink and the water, `shallow`,
a 30% tint of it, and `clay` a Lab colour. The page is an sRGB preview; the PDF carries the inks.

1. **Shared values** lists each colour as written, with a chip of its preview.
2. With **Select objects**, click the clay disc: the list of **Colour** includes **sea-ink** and
   **shallow**. Choose **shallow**: Source writes `fill: shallow`. Undo.
3. Type `0 60 80 10` in **CMYK**: Source writes
   `fill: (c: 0%, m: 60%, y: 80%, k: 10%)`. Choose **Fill** for **Overprint**: Source writes
   `overprint: fill`, which shows only in print. Undo both.
4. Choose **Type → Edit Style…**, pick **lead** and type `fill` in **Overprint**: the heading's
   text overprints in the PDF. Undo.
5. With nothing selected, **Properties › Paper and output › CMYK profile** reads Device CMYK.
   **Choose File…** with a CMYK ICC profile: Source writes `\document(cmyk-profile: …)`, and the
   PDF embeds it as its output intent.

Rules: [Values](LANGUAGE.md#values), [Print colour](OUTPUT.md#print-colour).

#### Print-ready

Open **Print-ready**: an A5 page with an sRGB sky, a CMYK band multiplied over it, a photograph, a
route map drawn in SVG, and text. `\document(cmyk-profile: "resources/litryn-cmyk.icc")` names
the press it is for, a profile of an ideal press that a print shop's own replaces.

1. Choose **File → Export…**, **Download PDF**: the map's exact black prints on the black
   plate alone, as the text does, and the band blends in CMYK.
2. Press **Download PDF/X-4**: `Print-ready-x4.pdf` is PDF/X-4, the format print shops ask for,
   its output intent the document's profile.
3. With nothing selected, clear **Properties › Document › Title** and press Enter: **Download
   PDF/X-4** writes nothing and says a PDF/X-4 needs a title, with **Show in Source**. Undo.
4. The sky and the band run 3 mm past the paper, into the page's `bleed: 3mm`. With **Edit text**
   the page is cut at its bleed, as it prints: the sky stops 3 mm past the paper's edge. In
   **Design** the rulers count millimetres from the paper's top left corner. Scroll: they move with
   the page. **View → Rulers** turns them off, and the page view reaches its pane's edges.
5. Choose **Select objects** and drag the sky 20 mm to the left: what stands past the bleed stays in
   view on the pasteboard, weaker, its handles at full strength. Choose **Edit text**: the page is
   cut at its bleed again. Undo.

At the command line: `litryn compile print-ready.litryn --pdf-standard x4`.

Rules: [PDF/X-4](OUTPUT.md#pdfx-4), [Layers and output](LANGUAGE.md#layers-and-output).

#### Export a document

Open **Tagged publication**.

1. Choose **File → Export…** (Ctrl+P): each section says who a file is for, a reader, a print shop,
   an e-reader or a web site, another Litryn user, what the file holds, and beside its buttons why
   it cannot be made now: **Download PDF/X-4** waits for the print shop's CMYK profile.
   **Download PDF** writes every page; **Download SVG** the one numbered in **Page**.
2. In Source change the `aside` frame's `width: 4in, height: 1in` to `width: 1in, height: 0.3in`
   and open Export again: it names the sidebar story, whose text has no room, and **Select Frame**
   goes to it. **Preflight** checks repeated text and problems too. Until the text has its room
   only the project and the source can be sent; the other downloads write nothing. Undo.
3. Open the PDF in a reader: its title bar reads **Tagged publication**, its bookmarks list the
   two headings, the second under the first, and its links follow, across the wrapped line too.
4. With nothing selected, **Properties › Document** shows the title, author, description and
   keywords `\document` writes. Type `structure, links` in **Keywords** and press Enter: Source
   writes the list, and the next PDF carries it.
5. Click in the closing quotation and press Enter: it breaks into two paragraphs of the quote,
   and Backspace joins them. In Source select a plain line and choose **Insert → Quote** to make
   it one.
6. Click the gradient and change its **Alternative text** in Properties: Source changes it on the
   `\image` inside the group, where it is written. Undo.

Rules: [Preflight and proof](OUTPUT.md#preflight-and-proof),
[Tagged PDF profile](OUTPUT.md#tagged-pdf-profile), [\quote](LANGUAGE.md#quote).

#### Export an EPUB book

Open **EPUB book** (`examples/ebook-river.litryn`): two chapters, a contents list, a river image
with alternative text, a footnote, an equation and a drawn tide chart.

1. Choose **File → Export…** (Ctrl+P) and press **Download EPUB**: `EPUB book.epub` is an EPUB 3
   book whose text reflows to the reader's screen. Its table of contents lists the chapters, the
   contents list links to them, the footnote and the equation keep their numbers, and the faces
   travel with it, cut to the characters the text uses and renamed. The dialog says the tide
   chart, which is no image file, is shown as its alternative text.
2. Press **Download HTML (.zip)**: the same text as a web page, `index.html` with its style sheet,
   pictures and faces in one archive.
3. Type a word into the first paragraph and press **Download EPUB** at once: the book holds the
   word, because export waits for the pages it composes.
4. Pages, page numbers and running heads are the page layout's and stay out of the book.

At the command line: `litryn compile ebook-river.litryn --format epub`, or `--format html` for a
folder.

Rules: [HTML and EPUB](OUTPUT.md#html-and-epub).

#### Recover a browser-owned document

In the browser-owned editor, click **Recovery off** in the status bar: the recovery panel opens
under the workspace. Select **Keep local recovery copies for this tab**.

1. Type in the document: the status bar item reads **Recovery copy** and the time of the last
   checkpoint kept, and the panel says so too. It is not a saved file.
2. Reload the page, click the recovery item and press **Restore** on the copy: the document
   returns with its exact bytes, an empty Undo and its Lua not trusted.
3. **Download recovery copy** saves the copy's bytes; **Discard** removes it.

Copies stay in this browser on this site: a private window, or clearing the site's data, removes
them, so save a file to keep the document.

Rules: [Local recovery](EDITOR_APP.md#local-recovery).

#### Extension authority

Open **Extension authority**: each paragraph shows what a command's Lua may make and what it
cannot claim. The gallery trusts it as it opens it.

1. Click in each paragraph: the direct text, the forwarded `\keep` input, the words after the
   generated label in `\aside` and the shown `\only-if` input take a caret, and what you type
   lands in the caller's own source.
2. The generated stamp, the repeated `\twice` output, the two `\calls` and the withheld
   paragraph take no caret. `\calls` reads 1 both times: each call runs alone.
3. Change `kind: Warning` to `kind: Danger`: the call is refused where it stands, before its Lua
   runs. Undo.
4. Change one letter inside a `\command`'s Lua: **Trust and run this document** returns, and the
   calls show as **Needs trust** blocks until you press it. Undo: the page runs again.

Opened from a file with **File → Open…**, the document runs nothing until **Trust and run this
document**, though Source still completes `\aside` from its declaration. At the command line it
needs `--evaluate`.

Rules: [\command](LANGUAGE.md#command), [Scripting](SCRIPTING.md).

#### Independent publishing SDK client

The browser-owned build also serves `publishing.html`, a small source-and-frame client on the same
engine: [Independent browser client](PUBLISHING_SDK.md#independent-browser-client).

### Worked documents

#### Generated report: structure from data

Open **Generated report**: one Lua table of findings and three `\section` calls make its numbered
headings, notes, figures and a table. Scroll to the bottom of a page. The blue mark beside
“River survey” comes from `\swatch` in the footer. In Source, change `9 * pt` in that
command to `15 * pt` and approve the changed script to see the mark widen on every page. Undo.

1. The **Outline** lists 1, 1.1, 1.2 and on, then 2, and Figure 1 and Table 1 under its
   **Figures** and **Tables** groups: the generated entries in logical order beside the
   authored ones. The first sentence's references
   to them read "section 1.1" and "Figure 1".
2. Click in the sentence under a generated heading and type: it lands in that `\section` call's
   braces. The generated heading, notes, chart and caption take no caret.
3. Choose **Select objects** and click Figure 1's chart, or the gauge before a section's
   **Source** line: it is chosen, outlined with no grip, and nothing is said. Properties shows
   **Object**, made by `\section`; press `\section` there and Source selects that whole call,
   where the object changes. Back on the page, Delete says so and changes nothing.
   Click the blue mark at the foot of the page and press `\swatch` in Properties to select
   the call in the footer.
4. In Source swap two `\section` calls: every number, reference, Table 1's rows and the Outline
   follow. Undo.
5. Change `key:reach` to `key:pier`: the call is refused before its Lua runs, since `pier` is
   not one of its choices. Undo.
6. In the findings, add `'Dredged'` to the bars finding's `notes`: the Lua changed, so **Trust
   and run this document** asks again. Press it: the bars section gains a note, its chart's bar
   and its gauge grow, and Table 1 reads 2. Undo, and trust again.
7. Each chart is `\bars`, a command that `returns: visual`, its Lua drawing one `doc.rectangle`
   for each finding. Change its `width = 43 * pt` to `20 * pt` and trust: every chart's bars
   narrow, Figure 4's too. Undo, and trust again.
8. Opened from a file with **File → Open…**, nothing runs: each call stands as a **Needs trust**
   block, and in Source a backslash still offers `section`, then `key:` and its three choices.

At the command line: `litryn compile generated-report.litryn --evaluate`.

Rules: [\command](LANGUAGE.md#command),
[Native Content construction](SCRIPTING.md#native-content-construction),
[Visual results](SCRIPTING.md#visual-results).

#### Editorial publication: fixed and intrinsic pages together

Open **Editorial publication**: a fixed cover, two paginates, `feature` and `dispatch`, each
growing on pages of its own, a sidebar page written in the feature's text after its map, and a
fixed back page. Its styles come from `styles/press.litryn` through the qualifier `press`, and no
Lua runs.

1. **Pages** shows seven pages: the cover, the feature's first page, the sidebar page, two more
   of the feature, the dispatch and the back. The cover's contents and every number are
   generated.
2. Paste a few paragraphs into the dispatch: only the dispatch takes another page. Undo.
3. In Source, add a few paragraphs before the map: the map moves to a later page and the sidebar
   page follows it. Undo.
4. Choose the sidebar page in **Pages**: **Layers** lists its frame, the picture's group and the
   panel, and under them the folio and wash it takes from the feature. Select the panel and press
   **Bring Forward**: it moves one step up, one Undo step.
5. In Source change `reading-order` to list `dispatch` before `feature`: the dispatch's figure
   becomes Figure 1 and the channel Figure 2, while the pages and their paint stay as they were.
   Undo.
6. In the **Outline**, open **Figures**, click the channel figure, change its **Id** `fig-channel` to `fig-river`
   and press **Rename id**: the figure in the feature and its reference in the dispatch change
   together, one Undo step.

Rules: [\paginate](LANGUAGE.md#paginate), [\page](LANGUAGE.md#page),
[numbering](LANGUAGE.md#numbering-logical-order-and-the-outline), [\use](LANGUAGE.md#use).

#### Field Notes: four-page editorial walkthrough

Open **Field Notes — four pages**: a cover and an article threaded through frames on three
pages, with a pull quote, a sidebar and a colophon; the `journal` artwork gives every page its
running head and folio.

1. On page 2, click in the article and type: the text runs on through page 3's left column and
   page 4's two columns. Undo restores the bytes. The running head and the folio take no caret.
2. With **Select objects**, click the article's frame on page 2, type `2.5in` in **Height** and
   press Enter: the article composes again through its three frames. Undo.
3. Choose **File → Export…** and press **Preflight**: no story blocks export. **Download
   PDF** writes the four pages.
4. **File → Download Project** keeps the source with its fonts and its river image. Open it
   with **File → Open…**: **Trust and run this document** is asked again, for the `\edition`
   command.

Rules: [\story](LANGUAGE.md#story), [\frame](LANGUAGE.md#frame),
[\artwork](LANGUAGE.md#artwork-body-choice).
