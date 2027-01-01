import type { ProjectionPatch } from './core/source_queue';
import {
    COMPOSITION_FIELDS,
    EDIT_REFUSALS,
    FLOW_OUTCOMES,
    PASTE_REASONS,
} from '../host/protocol_constants.mjs';
import type {
    BLENDS,
    BOX_PROPERTIES,
    FITS,
    FRAME_FIELDS,
    PARAGRAPH_FIELDS,
    BREAKS,
    INSERT_PLACES,
    REFERENCE_SHOWS,
    LEVELS_OF,
    PARAGRAPH_OPTIONS,
    STAND_INS,
    TABLE_OPERATIONS,
    TEXT_PROPERTIES,
    TREE_ACTIONS,
    TREE_FIELDS,
    EDGES,
    WRAPS,
    WRAP_SIDES,
} from '../host/protocol_constants.mjs';
/** The numbered kinds a counter style selects (LANGUAGE §8). */
type CountedElement = 'heading' | 'figure' | 'list' | 'table' | 'footnote' | 'endnote' | 'equation';

/** The numbered element round a paragraph (LANGUAGE §8): its kind, its label, and the counter
 * options it writes itself (`numbering`, `start`, `style`) and those its kind's `for:` style
 * writes (`numbering`, `reset-at`, `mark-style`, `label-style`; null when no editable style sets any), each as
 * written; in a caption, the `label-separator` its `for: \caption` style writes (null outside one). */
/** One option a call writes itself: its name, its value as written (null when it is no text) and
 * the byte where that value starts in the source, which a fixed value replaces. */
export type WrittenOption = readonly [name: string, value: string | null, start?: number];

/** What a paragraph can be made (EDITING "Paragraph kinds"). */
export type ParagraphKind = 'heading' | 'list' | 'numbered-list' | 'quote' | 'body';

/** The kinds of the paragraphs a selection touches: what every one of them is, what one of them at
 * least can be made, the level of headings all of one level, else 0, where none can be a list, the
 * problem a list would be there, else 0, and whether all that is no body text among them are
 * headings whose names, which references may use, keep them from it. */
export interface ParagraphKinds {
    now: readonly ParagraphKind[];
    can: readonly ParagraphKind[];
    level: number;
    problem: number;
    named: boolean;
}

export interface CountedReading {
    element: Exclude<CountedElement, 'list'>;
    /** A figure's kind, '' for the default. */
    kind: string;
    number: string;
    own: readonly WrittenOption[];
    style: readonly WrittenOption[] | null;
    caption: readonly WrittenOption[] | null;
}

/** A story for people: an id-less paginate's text `@@paginateN` is "Text flow N". */
export function storyName(id: string) {
    const text = /^@@paginate([1-9][0-9]*)$/.exec(id);
    return text ? `Text flow ${text[1]}` : id;
}
/**
 * The page, frame, paginate or story an id names (LANGUAGE §12), as "page map": a reference to
 * one reads its page and a link leads there in PDF; null when none has the id.
 */
export function elementTarget(
    state: Pick<PublishingState, 'pages' | 'frames' | 'flows' | 'stories'> | null | undefined,
    label: string,
) {
    if (!state) return null;
    if (state.pages.some((p) => p.id === label)) return `page ${label}`;
    if (state.frames.some((f) => f.id === label)) return `frame ${label}`;
    if (state.flows.some((f) => f.id === label)) return `text flow ${label}`;
    if (state.stories.some((s) => s.id === label)) return `story ${label}`;
    return null;
}
/** Where the page marks a problem when no text stands in its place (LANGUAGE "Problems and
 * their stand-ins"): its page, the graph frame whose coordinates its box is in (null: the page's),
 * and its box, left, top, right and bottom in layout units, a point when left equals right. */
export type ProblemMark = {
    page: number;
    frame: number | null;
    box: [number, number, number, number];
};
/** What the pages show in an error's place (LANGUAGE "Problems and their stand-ins"): `text` where a
 * command in text stands as it is written, whatever is wrong with it, else the error's class. */
export type StandIn = NonNullable<(typeof STAND_INS)[number]>;
/** A problem as a reply tells it (host/problem_list.mjs): its bytes in the source, `length` from
 * `at` on, and the text that shows them. `key` is its own as long as the page holds it, wherever an
 * edit moves it. */
export type Problem = {
    key: number;
    code: number;
    at: number;
    length: number;
    from: number;
    to: number;
    mark?: ProblemMark;
};
/** Which problem stands where in Source. */
export type PlacedProblem = Pick<Problem, 'code' | 'from' | 'to'>;
/** What else there is to say of a problem, asked for as it is shown. `note`: what follows its text
 * where the source before it decides it, as `litryn compile` says it (for a value its option
 * refuses, what the option takes); absent for none. `command`: where the command it is about
 * begins, absent for text no command holds. `stands`: what the pages show in its place, absent for
 * a warning, for what is left out of a text that holds none of it, and while no page shows this
 * revision. */
export type ProblemDetails = {
    note?: string;
    command?: number;
    stands?: StandIn;
};
export type FormatInfo = { state: number; on: boolean; off: boolean; reason: number };
export type CompositionState = {
    specified: number;
    paragraphs: number;
    mixed: number;
    scopeMixed: number;
    style: number;
    styleMixed: boolean;
    scopes: number[];
    language: {
        present: boolean;
        outcome: number;
        text: string;
        revealable: boolean;
        from: number;
        to: number;
    };
    capabilities: number;
    present: boolean;
    scoring: number[];
    optimized: boolean;
    justify: boolean;
    // 0 start, 1 justify, 2 center, 3 end, 4 center-justify, 5 full-justify, 6 end-justify, 7 outside, 8 inside.
    alignment: number;
    hyphenation: boolean;
    // Each justification range as exact source values: '75%', '99.9999%', '-0.4%'.
    wordSpacing: CompositionRange;
    glyphScaling: CompositionRange;
    letterSpacing: CompositionRange;
    protrusion: boolean;
    /** 0 from its text, 1 left to right, 2 right to left (LANGUAGE §6). */
    direction: number;
    composer: 'paragraph' | 'line';
    outcome: number;
    revealable: number;
    origins: { from: number; to: number }[];
    /** The `protrusion-amounts` list as Source writes it where it is written in this file, read
     * at the revision of the reading; absent when nothing is written there. */
    amountsText?: string;
};
/** One entry of a `protrusion-amounts` list (LANGUAGE §6): its characters and the Ratios they
 * hang at a line's left and right edges, '50%' or '50.5%', one or both. */
export type AmountEntry = { characters: string; left?: string; right?: string };
type CompositionRange = { min: string; desired: string; max: string };
export type ExactInches = { numerator: string; denominator: string };
export type SignedInches = ExactInches & { negative: boolean };
/** A frame's length as a change writes it: x and y may be negative. */
export type FrameInches = ExactInches & { negative?: boolean };
type GraphicChange = {
    kind: 'graphic-edit';
    graphicId: string;
    operation: 'create' | 'update';
    pageId: string;
    shape: 'rectangle' | 'ellipse' | 'line';
    lengths: SignedInches[];
    rgb: number[];
};
// The image tools. Create and update write the image's own placement: x and y, and at most one of
// width and height (both null: its natural size). Fit once, crop and fit edit the group holding the
// image alone, or wrap it in a new one; their lengths are in crop space (see the image row).
export type ImageChange = { kind: 'image-edit'; imageId: string } & (
    | {
          // Acquire the file and insert its call together in one journal step.
          operation: 'insert';
          imageId: '';
          digest: string;
          png: string;
          place: 'line' | 'block';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
      }
    | { operation: 'fit-once' }
    | {
          operation: 'crop';
          // The group's new box, and the image's x, y and width, in crop space.
          window: SignedInches[];
          placed: SignedInches[];
      }
    // `none` clears the group's fit and content-align; a fit's position is centre when omitted.
    | { operation: 'fit'; fit: GroupFit | 'none'; contentAlign?: ContentAlign }
    | {
          operation: 'create' | 'update';
          pageId: string;
          // The SHA-256 of the image file's exact bytes (a PNG, a JPEG, a PDF or an SVG).
          digest: string;
          // x, y, width, height: at most one size, and a null one follows the natural aspect.
          lengths: (SignedInches | null)[];
          // The file's bytes, base64: a PNG, a JPEG, a PDF or an SVG, told by its signature.
          png?: string;
      }
);
// Composition properties by their value-matrix paths, in wire order (protocol/editor_app.json
// compositionFields). Indices address the decoded scopes/origins arrays and specified/mixed masks;
// intentions name the field and give a limit as its exact source value, such as '50%' or '0.002em'.
export { COMPOSITION_FIELDS };
export type CompositionField = Exclude<
    (typeof COMPOSITION_FIELDS)[number],
    'word-spacing' | 'glyph-scaling' | 'letter-spacing' | 'scoring'
>;
export type FrameField = (typeof FRAME_FIELDS)[number];
/** A text property (LANGUAGE §6), as the engine's registry names it, each sent as its spelling:
 * OpenType's `small`, `false`, `[1, 3]`; tracking's `0.05em`; a strike's `true`, `false` or a
 * line, `(paint: rust, dash: [3pt, 2pt])`; overprint's `none`, `fill`, `stroke` or `both`; a text
 * stroke's `none`, a paint or a line; the character transforms' `2pt`, `-0.2em`, `80%`, `12deg`;
 * the other OpenType features' `["zero", "-calt"]`. */
export type TextStyleField = (typeof TEXT_PROPERTIES)[number];
/** What text does at an object (LANGUAGE §5 `wrap:`), and the side of it the text takes. */
export type WrapKind = (typeof WRAPS)[number];
export type WrapSide = (typeof WRAP_SIDES)[number];
/** An edge of a record of edges: a side of its box, or in a facing document its spine's side or
 * its outer one. */
export type WrapEdge = (typeof EDGES)[number];
/** A paragraph field (LANGUAGE §4, §6), as the engine's registry names it. */
export type ParagraphField = (typeof PARAGRAPH_FIELDS)[number];
/** A table command: a row or column put in or taken out, cells joined, the header row, whether it stays in one column, the next or
 * previous cell, the table taken away (litryn_table_operation). */
export type TableOperation = (typeof TABLE_OPERATIONS)[number];
/** What a level command acts on: the items of lists, headings, or whichever a paragraph is
 * (litryn_live_level_of). */
export type LevelOf = (typeof LEVELS_OF)[number];
/** Where what Insert puts in goes, from the text selected (EDITING "Blocks at the caret"). */
export type InsertPlace = (typeof INSERT_PLACES)[number];
export type ReferenceShow = (typeof REFERENCE_SHOWS)[number];

/** The unit a length was typed in: the source writes it in that unit when it is exact there. */
export type LengthUnit = 'in' | 'mm' | 'cm' | 'pt' | 'pc';

/** A text property's value, as a style or a paragraph writes it (LANGUAGE §6). */
type PropertyChange = {
    field: TextStyleField;
    inherit: boolean;
    value?: ExactInches;
    /** A size's unit as typed. */
    unit?: LengthUnit;
    text?: string;
    boolean?: boolean;
};

/** A format of the text typed next at the page's caret (EDITOR_APP "Formats at a caret"): first what
 * the edit that made a revision left there, then what is chosen: a mark turned on or off, a text
 * property's value, one that reads a shared value, or a character style. */
export type TypedFormat =
    | { readonly kept: string }
    | { readonly wrapper: number; readonly on: boolean }
    | { readonly property: PropertyChange }
    | { readonly bound: { readonly field: string; readonly value: string } }
    | { readonly style: string };

/** A paragraph field's value, as a style or a paragraph writes it (LANGUAGE §4, §6). */
type ParagraphFieldChange = {
    // Each but the tab, drop cap letter and list marker fields, which other edits write.
    field: Exclude<
        ParagraphField,
        'tab-size' | 'tab-stops' | 'drop-cap-letters' | 'drop-cap-style' | 'marker' | 'marker-gap'
    >;
    inherit: boolean;
    /** A first-line style's name (LANGUAGE §4), a declared style. */
    name?: string;
    value?: ExactInches;
    /** An absolute length as typed, or an em factor for leading only. */
    unit?: LengthUnit | 'em';
    /** A first-line indent's sign: it hangs the first line back toward the start edge. */
    negative?: boolean;
    breakBefore?: (typeof BREAKS)[number];
    keepWithNext?: number;
    count?: number;
};

/** A paragraph's own box option Properties for text writes (operation 95's box options). */
export type ParagraphBoxField = (typeof PARAGRAPH_OPTIONS.box)[number];
/** An option of the numbered element's kind, in its `for:` style. */
export type CounterField = (typeof PARAGRAPH_OPTIONS.counter)[number];
/** A box inset's side, written alone (LANGUAGE §6). */
type InsetSide = Extract<ParagraphBoxField, `inset-${string}`>;
/** Where a page's header or footer is written: a level and its slot. */
type MarginShown = { level: 'document' | 'paginate' | 'owner'; slot: number };
/** How a gesture came by its lengths, which the source then writes in whole steps of its own unit
 * (EDITING "Written source"): dragged to where the pointer is, moved by a key's distance, or
 * brought at least so far. A change without one gives its lengths as they are. */
export type Gesture = 'dragged' | 'nudged' | 'reached';
export type PublishingChange = AnyChange & { given?: Gesture };
type AnyChange =
    | { kind: 'style-duplicate' | 'style-delete'; style: string }
    | {
          kind: 'style-create';
          style: string;
          settings: Record<string, unknown>;
          composition: readonly (readonly [string, number | string])[];
      }
    | GraphicChange
    | ImageChange
    | {
          kind: 'paragraph-composition';
          target: string[];
          field: CompositionField;
          inherit: boolean;
          value?: number | string;
      }
    | {
          kind: 'style-composition';
          style: string;
          field: CompositionField;
          inherit: boolean;
          /** `protrusion-amounts` takes its list's entries; 0 writes the empty list. */
          value?: number | string | readonly AmountEntry[];
      }
    | ({ kind: 'style-property'; style: string } & PropertyChange)
    | { kind: 'text-style' | 'paragraph-style'; target: string[]; style: string }
    | ({ kind: 'style-paragraph'; style: string } & ParagraphFieldChange)
    // A paragraph's own fields (LANGUAGE §6), one checked edit: one set or removed (inherit),
    // all removed, all moved into its style, or all moved into a new style it then takes.
    | {
          kind: 'paragraph-fields';
          target: string[];
          /** remove-style: the style the paragraph takes itself removed. */
          action:
              | 'set'
              | 'clear'
              | 'update-style'
              | 'new-style'
              | 'remove-style'
              | 'box-on'
              | 'box-off';
          property?: PropertyChange;
          /** A paragraph field; a first line's style names a declared style. */
          paragraph?: ParagraphFieldChange;
          /** One of its box's options; the stroke's and the top and bottom edges' paint (by name
           * or `none`) and width (in points) change the stroke its scope or its style writes. */
          box?: { field: ParagraphBoxField; value: string };
          /** An option of the list round the paragraph, spelled as Source writes it ('' removes
           * it), written on that `\list`. */
          list?: { field: (typeof PARAGRAPH_OPTIONS.list)[number]; value: string };
          /** The numbering, start or style of the numbered element round the paragraph (a
           * heading, a caption's figure, a cell's table, a note, an equation), written on it. */
          counted?: { field: (typeof PARAGRAPH_OPTIONS.counted)[number]; value: string };
          /** An option of the numbered element's kind, in its `for:` style (or a new one); a
           * caption's `label-separator` in its `for: \caption` style. */
          countedKind?: { field: CounterField; value: string };
          /** An option bound to a shared value: `field` written as `value`, an expression
           * reading a `\let` value. */
          bound?: { field: string; value: string };
          /** Its `protrusion-amounts` list's entries, spelled natively. */
          amounts?: readonly AmountEntry[];
          style?: string;
      }
    | { kind: 'story-style'; story: string; style: string }
    // A story's composition: one field of the \block wrapping all of its text (LANGUAGE §6).
    | {
          kind: 'story-composition';
          story: string;
          field: CompositionField;
          inherit: boolean;
          value?: number | string;
      }
    | { kind: 'value-set'; value: string; expression: string }
    // One input of a use, its node `#N` (LANGUAGE §3): the value's expression, '' the default.
    | { kind: 'use-input'; use: string; input: string; expression: string }
    // A use of artwork `artwork` placed on page `pageId` (LANGUAGE §3), drawn where its artwork is
    // drawn, with the inputs it gives, each [name, expression].
    | { kind: 'use-place'; artwork: string; pageId: string; inputs: [string, string][] }
    // An object standing free in a story's text (`anchor: free`), named by that story and its
    // index among the story's figures, its box or a grip (`grip`, free_drag.ts dragWord) dragged
    // (dx, dy) of a gesture's steps.
    | { kind: 'free-move'; story: string; figure: number; grip: number; dx: number; dy: number }
    // An object in text that does not stand free carried to a text position, a collapsed visual
    // target of the shown publication (the page's `dropAt`): its call moves there, its anchor kept.
    | { kind: 'text-object-move'; story: string; figure: number; target: string[] }
    // An object in text, a figure included, deleted; `taking` when the last key beside it chose it
    // standing apart, which takes the spacing up to the caret's text with it.
    | {
          kind: 'text-object-delete';
          story: string;
          figure: number;
          publication: string;
          taking?: true;
      }
    // An object in text given options as spelled, '' removing one (EDITOR_APP "Objects in
    // text"): one source edit, an anchor's change converting what it reads otherwise.
    | { kind: 'text-object-set'; story: string; figure: number; options: [string, string][] }
    | { kind: 'font-add'; paths: string[] }
    | { kind: 'value-fix'; starts: number[] }
    /** A reference at the caret. For an unnamed target, its whole call and a proposed id. */
    | {
          kind: 'reference';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          call: readonly [number, number] | null;
          name: string;
          show: ReferenceShow;
      }
    /** The innermost element around the selection takes this style, or drops it for ''. */
    | {
          kind: 'element-style';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          style: string;
      }
    /** A table command on the table a format selection stands in (EDITOR_APP "Tables from the
     * page"). */
    | {
          kind: 'table-edit';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          operation: TableOperation;
      }
    /** What stands at a format selection, a list's items or headings, one level in or out (EDITING
     * "Levels"). */
    | {
          kind: 'paragraph-level';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          of: LevelOf;
          deeper: boolean;
      }
    /** The links of a format selection's text (EDITING "Links"): `link` the address or the id they
     * take, null to take them away and keep their text. */
    | {
          kind: 'link-edit';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          link: string | null;
      }
    /** `text`, source the editor spelled, put in at a format selection. For Code, literal text
     * at a caret and an empty string over a selection. */
    | {
          kind: 'insert';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          place: InsertPlace;
          text: string;
      }
    /** Every paragraph a format selection touches made a heading of `level` (1 to 6) each, or all
     * of them one list, numbered list or quote, or body text (EDITING "Paragraph kinds"). */
    | {
          kind: 'paragraph-kind';
          visual: boolean;
          target: string[];
          from: number;
          to: number;
          paragraph: ParagraphKind;
          level?: number;
      }
    | {
          kind: 'frame-geometry';
          frame: string;
          values: Partial<Record<FrameField, FrameInches>>;
          /** The values' typed unit; none for a derived change (a drag). */
          unit?: LengthUnit;
      }
    // `column-balance` (LANGUAGE §5): true writes it, false removes it.
    | { kind: 'frame-properties'; frame: string; columns: number; columnBalance: boolean }
    | {
          kind: 'page-tree';
          action: TreeAction;
          ids: string[];
          target?: string;
          before?: string;
          name?: string;
          // `tie`: where line ids[0], or a new one on page `target`, starts and ends, each an
          // object as an option spells it (`check.left`, `#4.left`) or a place; one left out stays.
          from?: string | [SignedInches, SignedInches];
          to?: string | [SignedInches, SignedInches];
          dx?: SignedInches;
          dy?: SignedInches;
          // `set`: one group field and its value; null removes the field. A shadow's or a
          // glow's value is that of `part`.
          field?: TreeField;
          value?: TreeValue;
          part?: ShadePart;
          edge?: WrapEdge; // The edge of a `wrap-gap`; all round without it.
      }
    // `\document(non-printing: [...])`: the document layers by index, bottom first from 0, each
    // once; none removes the field.
    | { kind: 'non-printing'; layers: number[] }
    | { kind: 'frame-thread'; story: string; order: string[] }
    | { kind: 'page-order'; order: string[] }
    // A declared page's or a flow's `decorations:`, artwork names in paint order.
    | { kind: 'owner-decorations'; owner: string; decorations: string[] }
    | {
          kind: 'frame-create';
          /** Omit to allocate the next free frame name. An empty story creates one. */
          frame?: string;
          pageId: string;
          story: string;
          after: string;
          values: Record<FrameField, FrameInches>;
          columns: number;
          unit?: LengthUnit;
      }
    | { kind: 'frame-fit'; frame: string; action: 'fit' | 'extend' }
    | {
          kind: 'flow-set';
          flow: string;
          field: FlowField;
          value?: ExactInches;
          /** A length's typed unit. */
          unit?: LengthUnit;
          columns?: number;
          // `column-balance` only: true writes it, false removes it.
          balance?: boolean;
      }
    | { kind: 'label-rename'; from: string; to: string }
    | { kind: 'figure-set'; figure: number; field: FigureField; value: string }
    | { kind: 'document-identity'; field: IdentityField; value: string }
    // One language's hyphenation exceptions (LANGUAGE §6), the words as typed: none removes it.
    | { kind: 'hyphenate-exceptions'; language: string; words: string }
    | { kind: 'page-numbering'; owner: string; field: 'numbering' | 'start'; value: string }
    | {
          kind: 'margin-text';
          /** A page or paginate; empty for the document. */
          owner: string;
          field: 'header' | 'footer';
          /** The value, then first, left, right and rest: null unwritten. */
          slots: MarginSlot[];
      }
    // Text typed on the page at `index` whose header or footer shows none or nothing: written
    // into the value that page shows, the caret after it there.
    | { kind: 'margin-typed'; index: number; field: 'header' | 'footer'; text: string }
    // A running head or the page count at the end of an artwork frame's text (LANGUAGE §8);
    // frame '' is the artwork's first text frame, level 0 any heading.
    | {
          kind: 'decoration-field';
          artwork: string;
          frame: string;
          field: 'running-head' | 'page-count';
          level?: number;
          which?: '' | 'first' | 'last';
          show?: HeadShow;
      }
    | {
          kind: 'counter-style';
          element: CountedElement;
          level: number;
          /** A figure's kind: '' (or 'figure') every figure. */
          figureKind?: string;
          field?: Exclude<CounterField, 'label-separator'>;
          /** An empty value removes the option. */
          value: string;
      }
    | { kind: 'graphic-paint'; graphic: string; color: string }
    | { kind: 'graphic-line'; graphic: string; part: StrokePart; value: string }
    | {
          kind: 'box-edit';
          box: string;
          field: BoxField;
          value: string;
          edge?: BoxEdge;
          style?: true;
          corner?: BoxCorner; // One corner of a `corner` change.
      }
    | { kind: 'page-create'; pageId: string };
/** What a line is tied to at one end: an object by its name, at a point of it where one is named. */
export type LineEnd = { object: string; point: ContentAlign | '' };
/** How a line goes that is tied to objects, turns or has a label: `null` for an end at a place, and
 * for a first turn and a label's place that are not given. */
type LineWay = {
    from: LineEnd | null;
    to: LineEnd | null;
    route: 'straight' | 'elbow';
    routeStyled: boolean; // Its styles give it a route.
    turnAt: SignedInches | null;
    corner: SignedInches;
    label: {
        at: SignedInches | null;
        share: { numerator: string; denominator: string } | null;
        side: 'top' | 'bottom' | 'left' | 'right' | 'center' | '';
    } | null;
};
/** A part of a drawn shape's stroke the inspector writes (LANGUAGE §5). */
// A shape's stroke part, its overprint, or its paint as CMYK, `80 10 0 20` (LANGUAGE §5).
export type StrokePart =
    | 'width'
    | 'dash'
    | 'cap'
    | 'join'
    | 'position'
    | 'start'
    | 'end'
    | 'overprint'
    | 'cmyk';
/** A page tree action (litryn_publishing_tree_action_kind), an image's own aside: `mask` paints
 * ids[0] through artwork `name` (`value: null` takes the mask away); `page-copy` copies master
 * page ids[0]'s content and own decorations into page `target`; `detach` copies artwork `name`,
 * page `target`'s last decoration, into the page; `page-delete` deletes designed page `target`
 * with all it holds; `tie` puts a line's ends at objects or places. */
export type TreeAction = Exclude<(typeof TREE_ACTIONS)[number], `image-${string}`>;
/** A field a `set` writes (litryn_publishing_tree_field): among them `skew`, x and y angles in degrees,
 * two exact ratios, and a group's arrangement (LANGUAGE §5): `arrange` row, column or grid, a
 * grid's `columns` or `rows`, a whole number, and the `gap`, a length. */
export type TreeField = (typeof TREE_FIELDS)[number];
export type TreeValue =
    | null
    | true // An effect added with its defaults or wrap-ignore enabled.
    // A shape or `bounds`, an artwork, a fit or a position, an effect's paint by name; a wrap, its
    // side, or its gap as source spells it.
    | string
    | SignedInches // A rotation or an opacity, as an exact ratio; an effect's blur or opacity.
    | SignedInches[] // A translation, an origin, a scale or a group's width and height.
    | { rect: SignedInches[] }
    | { rgb: number[] }; // An effect's paint as (r:, g:, b:).
/** A shadow's or a glow's part (LANGUAGE §5), or `effect`, the option itself. */
export type ShadePart = 'paint' | 'offset' | 'blur' | 'opacity' | 'effect';
/** A group's shadow or glow as the graph merged it over the defaults. */
type ShadeValues = {
    paint: number[]; // sRGB
    offset: SignedInches[];
    blur: SignedInches;
    opacity: SignedInches;
};
/** One slot of a header or footer as written (LANGUAGE "Headers and footers"). */
export type MarginSlot = null | 'none' | { text: string };
type FigureField = 'width' | 'height' | 'alt' | 'label' | 'anchor' | 'align' | 'span';
export type IdentityField =
    | 'title'
    | 'author'
    | 'description'
    | 'keywords'
    | 'cmyk-profile'
    | 'baseline-grid'
    | 'baseline-grid-start'
    | 'paper'
    | 'slug';
export type FlowField =
    | 'width'
    | 'height'
    | 'margin.top'
    | 'margin.right'
    | 'margin.bottom'
    | 'margin.left'
    | 'gutter'
    | 'columns'
    | 'column-balance'
    | 'bleed.top'
    | 'bleed.right'
    | 'bleed.bottom'
    | 'bleed.left'
    | 'size';
export type PublishingState = {
    version: 1;
    outcome: number;
    origin: { start: number; length: number };
    // The document's identity, from \document (LANGUAGE §7); keywords joined with ", ".
    // Its CMYK profile's project path (LANGUAGE §5), empty for device CMYK. Its hyphenation
    // exceptions (LANGUAGE §6), each language's words as written, in source order.
    identity?: {
        title: string;
        author: string;
        description: string;
        keywords: string;
        cmykProfile: string;
        exceptions: { language: string; words: string[] }[];
    };
    // \document(layers: [...]) bottom first, each with whether non-printing: lists it.
    documentLayers: { name: string; nonPrinting: boolean }[];
    // \document(baseline-grid:, baseline-grid-start:) (LANGUAGE §4): a zero increment is none.
    baselineGrid?: { increment: ExactInches; start: ExactInches };
    // The size a paginate or page writing none takes (PUBLISHING "Paginate and page order"):
    // \document's size, else A4.
    pageSize?: { width: ExactInches; height: ExactInches };
    // \document(paper-color:) (LANGUAGE §5): the preview's paper colour, 0xRRGGBB, and its name
    // when it is one; absent without one (white).
    paper?: { rgb: number; name: string };
    pages: {
        id: string;
        width: ExactInches;
        height: ExactInches;
        // Each edge from the trim, top, right, bottom, left (LANGUAGE §7).
        bleed: ExactInches[];
        slug: ExactInches[];
        // Its margins, top, right, bottom, left, each on its side.
        margins: ExactInches[];
        // Generated occurrence `occurrence` of `flow`; null/0 for declared pages.
        flow: number | null;
        occurrence: number;
        // A page written in a paginate's text: that paginate, and whether it paints its
        // decorations for want of its own. Null/false otherwise.
        written: number | null;
        inherits: boolean;
        side: 'left' | 'right' | null; // With a binding.
        // What a break made of it (LANGUAGE §7): a page a `break-before` page break opens
        // (it takes first: decorations), or a blank page a side break or a root spread inserts,
        // which carries nothing and is never source.
        opening: 'opened' | 'blank' | null;
        // A page of a spread (LANGUAGE §7): its first, or one after it; the canvas shows a
        // spread's pages side by side.
        spread: 'first' | 'next' | null;
        // The header and the footer it shows (LANGUAGE "Headers and footers"): the level
        // writing it, the document, the paginate a page is written in or its owner (its own
        // \page, or the paginate making it), and the slot there (MarginSlot's order); null where
        // none writes one.
        shows: Record<'header' | 'footer', MarginShown | null>;
        // Its label (LANGUAGE §7), and its producer's numbering: and start: as written.
        label: string;
        numbering: string | null;
        start: number | null;
    }[];
    flows: {
        id: string;
        lengths: ExactInches[];
        columns: number;
        columnBalance: boolean; // `column-balance: true`: its last page's columns balance.
        story: number;
        minimum: number;
        occurrences: number;
        firstPage: number | null;
        bleed: ExactInches[]; // Its generated pages', top to left, as on a right page.
    }[];
    furniture: { id: string }[];
    images: {
        id: string;
        page: number;
        digest: string;
        lengths: (SignedInches | null)[];
        // The group holding the image alone (its fit and box are that node's values), and that
        // group when a crop or fit edits it in place; otherwise they wrap the image in a new one.
        parent: number | null;
        group: number | null;
        // In crop space: the group node's own coordinates, where its box is (0, 0, width,
        // height), or the image's parent's when group is null. The window is the box (the
        // image's rectangle without one); placed is the image's rectangle through the fit.
        window: SignedInches[];
        placed: SignedInches[];
        /** The placement's own text. Empty marks decoration, absent means unspecified. */
        alt?: string;
        /** Effective resolution on the two image axes through the full placement. */
        ppi?: [number, number];
        paint: number;
        node: number;
    }[];
    graphics: {
        id: string;
        page: number;
        shape: 'rectangle' | 'ellipse' | 'line' | 'path' | 'shape';
        // A drawn outline's ('shape'): its declared name, or union, intersect or subtract.
        outline: string;
        lengths: SignedInches[];
        rgb: number[];
        paint: number;
        node: number;
        // What `rgb` holds, a fill or a line's stroke, and whether the shape itself writes it.
        fill: BoxPaint;
        fillWritten: boolean;
        // Its stroke: whether it paints one, how it is written, its width and its parts' words.
        stroke: {
            painted: boolean;
            form: 'none' | 'paint' | 'record' | 'named' | 'edges';
            width: SignedInches;
            // Any shape's but a line's: its paint and colour; then whether the shape writes the
            // paint and the width, which are otherwise the default line's or a style's.
            paint: BoxPaint;
            rgb: number[];
            paintWritten: boolean;
            widthWritten: boolean;
            cap: 'butt' | 'round' | 'square';
            join: 'miter' | 'round' | 'bevel';
            position: 'center' | 'inside' | 'outside';
            start: 'none' | 'arrow' | 'triangle' | 'circle' | 'bar';
            end: 'none' | 'arrow' | 'triangle' | 'circle' | 'bar';
            dash: 'solid' | 'dashed' | 'dotted' | 'custom';
        };
        // Print colour (LANGUAGE §5): which paints overprint, its fill's ink (a line's
        // stroke's), and a CMYK ink's shares in hundredths of a percent.
        overprint: 'none' | 'fill' | 'stroke' | 'both';
        ink: 'rgb' | 'gray' | 'cmyk' | 'lab' | 'spot' | 'registration';
        cmyk: number[] | null;
        // A line's that is tied to objects, turns or has a label (LANGUAGE §5).
        line?: LineWay;
    }[];
    instances: {
        page: number;
        item: number;
        lengths: ExactInches[];
        paint: number;
    }[];
    stories: {
        id: string;
        firstFrame: number | null;
        style: number | null;
        flow: number | null;
    }[];
    styles: {
        // `#N` (or `library.#N`) for a `for:` style with no name of its own.
        id: string;
        base: number | null;
        // The entire declaration in this source, in bytes. No location for another file's.
        declaration?: { start: number; length: number };
        // Other written symbols spelling this name. Absent for selectors or an incomplete scan.
        nameReferences?: number;
        // Its `for:` selector: the command it styles by default, and the options naming it.
        for: { command: string; level: number | null; kind: string | null } | null;
        paragraph: {
            specified: number;
            // A relative leading (LANGUAGE §6) is `relative`, its em written in Source.
            lengths: (ExactInches & { relative?: boolean })[];
            breakBefore: (typeof BREAKS)[number];
            keepWithNext: number;
            orphans: number;
            widows: number;
        };
        // The paragraph box properties it sets (LANGUAGE §6).
        box: (typeof BOX_PROPERTIES)[number][];
        // Each option it writes, by name, with its value's byte span in the source; none for a
        // library's or another file's.
        written: Record<string, { start: number; length: number }>;
        // Options set in another file. These names confer no source location here.
        external?: readonly string[];
    }[];
    frames: {
        // Generated flow body frames are derived and read-only.
        generated: boolean;
        flow: number | null;
        occurrence: number;
        id: string;
        page: number;
        story: number;
        next: number | null;
        columns: number;
        columnBalance: boolean; // `column-balance: true`; a generated frame takes its flow's.
        wrapIgnore: boolean;
        // `vertical-align`: where its composed text stands in its box.
        verticalAlign: 'top' | 'center' | 'bottom' | 'justify';
        // `first-baseline`, and its length when it is one (else zero).
        firstBaseline: 'ascent' | 'cap-height' | 'x-height' | 'leading' | 'length';
        firstBaselineLength: ExactInches & { negative: false };
        // Auto-size (`grow`): null for a height written; otherwise its height (and
        // with up its y) are derived from its text, read-only.
        grow: 'down' | 'up' | null;
        // No width written: derived from its text.
        wide: boolean;
        // `shape:` (LANGUAGE §5): its kind, and a declared outline's index into `shapes`.
        // Text on a path: `along` a declared outline or another call, and its side.
        frameShape: {
            kind: 'ellipse' | 'rectangle' | 'named' | 'other' | 'along' | 'along-other';
            outline: number | null;
            bottom: boolean;
            align: 'baseline' | 'center' | 'ascender' | 'descender'; // `path-align`.
            effect: 'rainbow' | 'skew' | 'ribbon' | 'stair' | 'gravity'; // `path-effect` (93).
            offset: [string, string]; // Its bounds' start from x and y, Q31.32 inches.
        } | null;
        paint: number;
        node: number | null;
        lengths: SignedInches[]; // x and y may be negative; the others never are.
    }[];
    // The ordered page tree: containment and sibling order, derived from source.
    owners: {
        kind: 'page' | 'flow' | 'artwork';
        id: string;
        flow: number | null;
        first: number;
        end: number;
        reveal: { start: number; length: number };
    }[];
    nodes: {
        id: string;
        kind: 'group' | 'frame' | 'graphic' | 'image' | 'instance' | 'text';
        owner: number;
        parent: number | null;
        end: number;
        depth: number;
        leaves: number;
        reveal: { start: number; length: number };
        effects: Record<
            | 'position'
            | 'rotation'
            | 'scale'
            | 'clip'
            | 'mask'
            | 'opacity'
            | 'matrix'
            | 'blend'
            | 'shadow'
            | 'glow'
            | 'feather',
            boolean
        >;
        nonPrinting: boolean; // On a non-printing document layer: shown here, never output.
        label?: true; // The label of the line before it.
        artwork?: number; // The artwork an instance places, as an owner row.
        ownStyle?: number; // The style the object itself names, as a style row.
        use?: boolean; // An instance written as the artwork's name, not a decoration.
        on: 'all' | 'first' | 'rest' | 'side'; // A decoration's pages; 'side' by left or right.
        layer: string | null; // Its document layer, on a top-level row when layers are declared.
        world: string[]; // Local to page coordinates: a, b, c, d, e, f as signed Q31.32.
        content: string[]; // Its children's coordinates to the page: world, then a group's fit.
        values?: GroupValues;
        box?: BoxValues; // A frame's own paint and a frame's or rectangle's corner.
    }[];
    // Each resolved page's flattened paint order, earliest first.
    layers: {
        page: number;
        owner: number;
        node: number | null;
        object: number | null;
        kind: 'group' | 'frame' | 'graphic' | 'image' | 'region' | 'item' | 'instance';
        depth: number;
        paint: number;
        source: number | null; // A graphic or image's index in the installed page's paint.
        // An artwork painting on several document layers: the layer this row paints its part of.
        part: number | null;
    }[];
    shapes: { id: string }[]; // Declared shapes a clip can name.
    fonts: { family: string; face: string }[]; // What this document's \\font declarations provide.
    // Shared values with their readers, and each field that reads one. Explanation only.
    values: {
        id: string;
        start: number;
        length: number;
        readers: number;
        spelled: string;
        expression: string; // Empty when too long to edit here, or a library's.
    }[];
    bindings: {
        owner: string;
        field: string;
        start: number;
        length: number;
        value: number; // Index into values; -1 when a value function's call computes the field.
        spelled: string;
    }[];
    // Artworks' inputs (LANGUAGE §3): the artwork's owner row, the default as
    // written (the type a required one names), '' when too long to edit here.
    inputs: {
        owner: number;
        id: string;
        kind:
            | 'length'
            | 'color'
            | 'paint'
            | 'string'
            | 'list'
            | 'choice'
            | 'angle'
            | 'percentage'
            | 'number'
            | 'integer'
            | 'boolean'
            | 'geometry';
        required: boolean;
        text: string;
    }[];
    // What each use gives its artwork's inputs: the use's node, the input's row, the value's
    // bytes in source and its text, '' when too long to edit here.
    useArguments: { node: number; input: number; start: number; length: number; text: string }[];
    /** Each header and footer this file writes (LANGUAGE "Headers and footers"): its owner, the
     * value's bytes, then by slot (the value, first, left, right, rest) its kind and, for text,
     * the bytes between its braces. */
    margins: {
        owner: 'document' | 'flow' | 'page';
        index: number; // The flow's or page's row; 0 for the document.
        field: 'header' | 'footer';
        start: number;
        length: number;
        slots: {
            kind: 'unset' | 'none' | 'text' | 'other';
            start: number;
            length: number;
            text: string; // A text's bytes as written; empty for another.
        }[];
    }[];
};
type GroupValues = {
    position: SignedInches[] | null;
    origin: SignedInches[] | null;
    rotation: SignedInches | null;
    skew: SignedInches[] | null;
    scale: SignedInches[] | null;
    opacity: SignedInches | null;
    clipId: string;
    maskId: string;
    clipRect: SignedInches[] | null;
    clipBounds: boolean; // `clip: bounds`: the group's own box.
    clipOutline: boolean; // `clip: outline`: its children's combined outline.
    box: SignedInches[] | null; // A group's width and height.
    fit: GroupFit | null;
    contentAlign: ContentAlign; // Meaningful with a fit; `center` otherwise.
    blend: BlendMode | null; // How the finished group composites; null for normal.
    shadow: ShadeValues | null;
    glow: ShadeValues | null;
    feather: SignedInches | null; // A feather's length.
    // Its text wrap: its kind; its side; its gap as its option writes it, one length or a record
    // of its edges, '' for none; and whether text can follow its outline.
    wrap: WrapKind;
    wrapSide: WrapSide;
    wrapGap: string;
    wrapOutline: boolean;
    // How a group arranges its children (LANGUAGE §5), a grid's count and the
    // gap; `arranged`: this node's place is its group's arrangement, so it does not move alone.
    arrange: 'none' | 'row' | 'column' | 'grid';
    columns: number | null;
    rows: number | null;
    gap: SignedInches | null;
    arranged: boolean;
};
/** What a running head shows of its heading (LANGUAGE §8). */
export type HeadShow = 'label' | 'number' | 'title' | 'label-title';

/** A paint as a box's inspector shows it: none, written otherwise than by a name, or a
 * built-in colour or shared value (an index into values) by its name. */
export type BoxPaint =
    | { kind: 'none' }
    | { kind: 'written' }
    | { kind: 'named'; name?: string; value?: number };
/** A box's edges, clockwise from the top (LANGUAGE §12). */
export type BoxEdge = 'top' | 'right' | 'bottom' | 'left';
/** One edge of a box's stroke by edge: how it is written, its paint, and its width when it
 * paints. */
type EdgeValues = {
    edge: BoxEdge;
    form: 'none' | 'paint' | 'record' | 'named';
    paint: BoxPaint;
    width: SignedInches | null;
};
/** A frame's own paint and a frame's or rectangle's corner (LANGUAGE §5), and its stroke's
 * edges when it is stroked by edge (§12). */
export type BoxValues = {
    fill: BoxPaint;
    stroke: BoxPaint;
    strokeForm: 'none' | 'paint' | 'record' | 'named' | 'edges';
    strokeWidth: SignedInches | null;
    corner: 'none' | 'length' | 'record';
    radius: SignedInches | null;
    // Each corner's radius, top-left, top-right, bottom-right, bottom-left, when one is written,
    // and each part the box takes from its object style (§6), not written on it: its fill, its
    // stroke's paint and width, each edge's paint and width and each corner, in that order.
    radii: SignedInches[] | null;
    fromStyle: BoxFromStyle;
    edges: EdgeValues[] | null;
};
/** Which parts of a box its object style gives (LANGUAGE §6): edges top, right, bottom, left;
 * corners clockwise from the top left. */
type BoxFromStyle = {
    fill: boolean;
    paint: boolean;
    width: boolean;
    edgePaint: boolean[];
    edgeWidth: boolean[];
    corners: boolean[];
};
/** A box's corners, clockwise from the top left (LANGUAGE §5). */
export type BoxCorner = 'top-left' | 'top-right' | 'bottom-right' | 'bottom-left';
/** The box option the frame and shape inspectors write (LANGUAGE §5): `edge-paint` and
 * `edge-width` with the edge they change. */
export type BoxField =
    | 'fill'
    | 'stroke'
    | 'stroke-width'
    | 'corner'
    | 'edge-paint'
    | 'edge-width'
    | 'inset'
    | InsetSide
    | 'box-width'
    | 'shape'
    | 'path-side'
    | 'path-align'
    | 'path-effect'
    | 'vertical-align'
    | 'first-baseline'
    // A frame's `column-rule:` as a colour's name, or none.
    | 'column-rule';
/** How a group fits its children into its box (LANGUAGE §5), as the engine names it. */
type GroupFit = Exclude<(typeof FITS)[number], null>;
/** A group's blend mode (LANGUAGE §5), normal aside: the modes PDF and CSS share. */
type BlendMode = Exclude<(typeof BLENDS)[number], null>;
// Only assigned names can be the reason an edit or a paste was refused.
const EDIT_REFUSAL_NAMES: ReadonlySet<unknown> = new Set(EDIT_REFUSALS.slice(1));
const PASTE_REASON_NAMES: ReadonlySet<unknown> = new Set(
    PASTE_REASONS.filter((name) => name !== null),
);
export type ContentAlign =
    | 'top-left'
    | 'top'
    | 'top-right'
    | 'left'
    | 'center'
    | 'right'
    | 'bottom-left'
    | 'bottom'
    | 'bottom-right';
// An export with `problems` writes a document with problems as it composes, each standing in (the
// user's Export anyway; LANGUAGE "Problems and their stand-ins"); without it such a
// document is refused.
export type ProofRequest =
    | { kind: 'preflight' }
    | { kind: 'pdf'; problems?: true }
    | { kind: 'svg'; page: number; problems?: true }
    // PDF/X-4, made at `time`, whole seconds since 1970 UTC.
    | { kind: 'pdfx'; time: number; problems?: true }
    // Reflowable output (OUTPUT "HTML and EPUB"): an EPUB, or the HTML as one ZIP archive, made at
    // `time`; `title` names a document with no title of its own (1 to 255 bytes of UTF-8).
    | { kind: 'epub' | 'html'; time: number; title: string; problems?: true };
type FlowState = {
    outcome: (typeof FLOW_OUTCOMES)[number];
    failed: number | null;
    passes: number;
    unplaced: number;
};
// A book context's two project paths, distinct. Their form is the host's to check (a library's
// path, projectLibraryPathAllowed), where they are opened: any length, as any path.
function validBook(value: unknown): value is { main: string; path: string } {
    const path = (p: unknown) => typeof p === 'string' && p.length > 0;
    const b = value as { main: unknown; path: unknown } | null;
    return (
        !!b &&
        typeof b === 'object' &&
        Object.keys(b).length === 2 &&
        path(b.main) &&
        path(b.path) &&
        b.main !== b.path
    );
}
/** A written scope round a paragraph, nearest first: whether it is the paragraph's own (it holds
 * no other paragraph) and a cell, the style it names, and the paragraph fields it writes, each
 * value as written (null when it is no text). */
export interface ParagraphScope {
    own: boolean;
    cell: boolean;
    /** Its `indent-next` (LANGUAGE §4) as the publication resolved it, from its options, its
     * style and its `for:` styles; null where it takes none. */
    after: boolean | null;
    style: string;
    fields: readonly WrittenOption[];
}

/** The text properties of the words selected, or of the text typed next at the page's caret
 * (EDITOR_APP "Values of selected text"). */
export interface SelectedText {
    /** The names of those the words differ in. */
    mixed: readonly string[];
    /** Each one something nearer the words than their paragraph gives them, or, over several
     * paragraphs, than their document: its value as written, null for a built-in look's, the byte
     * where that starts, null where no one place in the source has it, and whether a command round
     * the words writes it. */
    given: readonly (readonly [
        name: string,
        value: string | null,
        start: number | null,
        own: boolean,
    ])[];
    /** What the words resolve to alike, by name, as `effective` below. */
    effective: Readonly<Record<string, string>>;
    /** At a caret: whether its paragraph has no text yet, the marks typed text takes, a bit for
     * each wrapper, and which of the formats chosen there change nothing, by their place among
     * them. */
    caret?: true;
    empty?: boolean;
    marks?: number;
    idle?: readonly number[];
}

/** Why a format chosen at a caret cannot be written there: the reason a format is refused by, or
 * the code of the problem it would be, the other 0. */
export interface RefusedText {
    caret: true;
    refused: number;
    problem: number;
}

export type Snapshot = {
    flow: FlowState;
    fit?: { outcome: string; added: number; probes: number };
    treeRefusal?: string | null;
    // Why a typed edit on the page, a table command or a paragraph's kind was refused
    // (EDIT_REFUSALS), as core/session_refusals.ts says it.
    editRefusal?: string | null;
    // A refused Open with files: the path of the file the session refused.
    refusedFile?: string | null;
    /** The object in text a committed change wrote (a free object moved or resized, one set,
     * carried by a drop or drawn on a paginate's page): where its call starts in this revision's
     * projection, as the objects of its publication list it (`source`); null for none. */
    writtenObjectStart?: number | null;
    // A refused image tool's file, supply or Open with files: its image file's problem code.
    refusalProblem?: number | null;
    libraryGeneration?: number;
    // The book this document is one file of (LANGUAGE §7): its main file's project path and
    // this file's; null when it is a book's main file or no book's.
    book?: { main: string; path: string } | null;
    // An opened project's release faces this build does not have, as "FAMILY VERSION": this
    // build's faces of those families are used.
    releaseDiffers?: string[];
    selectedStory?: string | null;
    /** Why a paste's source is not in the document and its plain text is (PASTE_REASONS), what of
     * the source is the reason ('' for no one thing) and a problem's code; null otherwise. */
    paste?: { reason: string; name: string; problem: number | null } | null;
    compositionView?: string;
    commandCpuUs: number;
    liveBytes: string;
    peakBytes: string;
    fonts: { name: string; sha256: string }[];
    composition: CompositionState | null;
    usage: {
        packetBytes: number;
        svgBytes: number;
        totalOverflow: string;
        searchDetails: Record<string, number>;
        cpuUs: number[];
        lineDetails: {
            line: number;
            page: number;
            body: string;
            target: string;
            logical: string;
            optical: string;
            residual: string;
            origin: string;
            left: string;
            right: string;
            flags: number;
        }[];
        shaperCalls: number;
        outlineCalls: number;
        providerCalls: number;
        expansion: number;
        tracking: number;
        optical: number;
        overfull: number;
        candidates: number;
        automaticBreaks: number;
        unavailableLanguages: number;
        optimized: boolean;
        states: number;
        edges: number;
        certified: number;
        exact: number;
        lines: number;
        spaces: number;
        configured: boolean;
        unavailable: boolean;
    };
    patch: ProjectionPatch;
    reveal: string[] | null;
    /** Identical keys committed after the first in this visual edit. */
    repeated?: number;
    /** This visual edit left its caret formatting for the text typed next there. */
    formatsKept?: true;
    problems: readonly Problem[];
    format: FormatInfo;
    /** The interval a reveal maps to, or Undo or Redo restored; `object` when that step changed an
     * object (EDITOR_APP "Undo and Redo of an object"). */
    postSelection: null | { from: number; to: number; object?: boolean };
    document: string;
    revision: string;
    content: string;
    ackRevision: string;
    projection: string;
    source: string;
    /** Each atom of the projection (EDITOR_APP "Source projection"): its unit, shown as U+FFFD,
     * the first of its exact source bytes and how many, three numbers each, in order. */
    atoms: number[];
    // Changes whenever the project's files do; recovery reads them again then.
    filesGeneration?: number;
    highWater: string;
    cursor: number;
    steps: number;
    truncated: number;
    /** What was last set stands on a paragraph with nothing typed in it, and goes as the caret
     * does (`paragraph-leave`). */
    provisional: boolean;
    status: number;
    committed: boolean;
    trusted: boolean;
    authorized: boolean;
    preview: string;
    name: string;
    nameVersion: string;
    build: string;
    buildDirty: boolean;
    workerBuild: string;
    eol: string;
    bom: boolean;
    diagnostic: string;
    phase: number;
    renderStatus: number;
    documentOutcome: number;
    artifact: null | {
        url: string;
        revision: string;
        publication: string;
        generation: string;
        sections?: boolean;
    };
    protocols: Record<string, number>;
    snapshot: string;
    saved: boolean;
    exported: boolean;
    /** Nothing in it changed since it began: a `new` document, or one `opened` from its file. */
    untouched: 'new' | 'opened' | null;
    savedRevision: string;
    exportedRevision: string;
};
export type SourceChange = { from: number; to: number; text: string };

const U64_MAX = (1n << 64n) - 1n;
export function decimalIdentity(value: unknown): value is string {
    return typeof value === 'string' && /^\d{1,20}$/.test(value) && BigInt(value) <= U64_MAX;
}

/** Validate authority-bearing JSON before it enters session state. Diagnostic
 * payloads remain observations; they are never permission or source authority. */
// Canonical base64 text: whole quanta of the alphabet, `=` only as one quantum's padding. Checked
// without a pattern that backtracks per quantum, which overflows the regular expression stack on
// a file of a few megabytes.
export function base64Text(value: string) {
    const body = value.endsWith('==')
        ? value.slice(0, -2)
        : value.endsWith('=')
          ? value.slice(0, -1)
          : value;
    return value.length % 4 === 0 && !/[^A-Za-z0-9+/]/.test(body);
}

/** Atoms in order, each on a unit of the projection and its U+FFFD, a run of at least one byte. */
function validAtoms(atoms: unknown, units: number): atoms is number[] {
    if (!Array.isArray(atoms) || atoms.length % 3) return false;
    for (let i = 0; i < atoms.length; i += 3) {
        const [unit, byte, length] = atoms.slice(i, i + 3) as number[];
        if (
            !Number.isSafeInteger(unit) ||
            !Number.isSafeInteger(byte) ||
            !Number.isSafeInteger(length) ||
            unit < 0 ||
            unit >= units ||
            byte < 0 ||
            length < 1 ||
            (i && (unit <= atoms[i - 3] || byte < atoms[i - 2] + atoms[i - 1]))
        )
            return false;
    }
    return true;
}

/** The source and its projection as the page holds them: each string on demand, and how many units
 * the projection has. */
export type HeldText = { source(): string; projection(): string; units: number };

/** A reply's snapshot; `held` gives the texts of one that carries only what changed of them. */
export function parseSnapshot(value: unknown, held?: HeldText): Snapshot {
    if (!value || typeof value !== 'object') throw Error('Malformed editor snapshot');
    const item = value as Record<string, unknown>;
    for (const key of [
        'document',
        'revision',
        'content',
        'highWater',
        'ackRevision',
        'snapshot',
        'savedRevision',
        'exportedRevision',
        'nameVersion',
    ]) {
        if (!decimalIdentity(item[key])) throw Error(`Invalid snapshot identity: ${key}`);
    }
    const flow = item.flow as FlowState | undefined;
    if (
        !flow ||
        !(FLOW_OUTCOMES as readonly string[]).includes(flow.outcome) ||
        !(flow.failed === null || (Number.isSafeInteger(flow.failed) && flow.failed >= 0)) ||
        !Number.isSafeInteger(flow.passes) ||
        flow.passes < 0 ||
        !Number.isSafeInteger(flow.unplaced) ||
        flow.unplaced < 0
    )
        throw Error('Invalid continuation state');
    for (const key of ['committed', 'trusted', 'saved', 'exported', 'bom']) {
        if (typeof item[key] !== 'boolean') throw Error(`Invalid snapshot flag: ${key}`);
    }
    if (item.untouched !== null && item.untouched !== 'new' && item.untouched !== 'opened')
        throw Error('Invalid snapshot origin');
    for (const key of ['status', 'phase', 'renderStatus', 'cursor', 'steps']) {
        if (!Number.isSafeInteger(item[key]) || Number(item[key]) < 0)
            throw Error(`Invalid snapshot count: ${key}`);
    }
    // A validated replacement supplies the exact source and projection on demand.
    // Whole replies always have to supply their own strings.
    const text = { enumerable: true, configurable: true };
    if (held)
        Object.defineProperties(item, {
            source: { ...text, get: held.source },
            projection: { ...text, get: held.projection },
        });
    for (const key of held ? ['name', 'preview'] : ['source', 'projection', 'name', 'preview']) {
        if (typeof item[key] !== 'string') throw Error(`Invalid snapshot text: ${key}`);
    }
    const units = held?.units ?? (item.projection as string).length;
    if (!validAtoms(item.atoms, units)) throw Error('Invalid snapshot atoms');
    const paste = item.paste as Record<string, unknown> | null | undefined;
    if (
        paste &&
        (!PASTE_REASON_NAMES.has(paste.reason) ||
            typeof paste.name !== 'string' ||
            (paste.problem !== null && !Number.isSafeInteger(paste.problem)))
    )
        throw Error('Invalid paste reason');
    if (
        item.filesGeneration !== undefined &&
        (!Number.isSafeInteger(item.filesGeneration) || Number(item.filesGeneration) < 0)
    )
        throw Error('Invalid files generation');
    if (
        item.editRefusal !== undefined &&
        item.editRefusal !== null &&
        (typeof item.editRefusal !== 'string' || !EDIT_REFUSAL_NAMES.has(item.editRefusal))
    )
        throw Error('Invalid edit refusal');
    if (
        item.refusalProblem !== undefined &&
        item.refusalProblem !== null &&
        (!Number.isSafeInteger(item.refusalProblem) ||
            Number(item.refusalProblem) <= 3000 ||
            Number(item.refusalProblem) >= 4000)
    )
        throw Error('Invalid refusal problem');
    if (
        item.refusedFile !== undefined &&
        item.refusedFile !== null &&
        (typeof item.refusedFile !== 'string' || !item.refusedFile.length)
    )
        throw Error('Invalid refused file');
    if (
        item.writtenObjectStart !== undefined &&
        item.writtenObjectStart !== null &&
        (!Number.isSafeInteger(item.writtenObjectStart) ||
            Number(item.writtenObjectStart) < 0 ||
            Number(item.writtenObjectStart) > units ||
            item.committed !== true)
    )
        throw Error('Invalid written object');
    if (item.book !== undefined && item.book !== null && !validBook(item.book))
        throw Error('Invalid book context');
    if (
        !item.protocols ||
        typeof item.protocols !== 'object' ||
        (item.protocols as Record<string, unknown>).app !== 8
    )
        throw Error('Unsupported editor snapshot protocol');
    if (item.artifact !== null) {
        const artifact = item.artifact as Record<string, unknown> | undefined;
        if (
            !artifact ||
            typeof artifact.url !== 'string' ||
            !['revision', 'publication', 'generation'].every((key) =>
                decimalIdentity(artifact[key]),
            )
        )
            throw Error('Invalid publication identity');
    }
    return value as Snapshot;
}
