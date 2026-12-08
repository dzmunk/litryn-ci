import type { ProjectionPatch } from './source_queue';
/** A story for people: an id-less paginate's text `@@paginateN` is "Paginate N text". */
export function storyName(id: string) {
    const text = /^@@paginate([1-9][0-9]{0,5})$/.exec(id);
    return text ? `Paginate ${text[1]} text` : id;
}
export type Problem = { code: number; from: number; to: number };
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
    objective: number;
    scoring: number[];
    optimized: boolean;
    justify: boolean;
    alignment: number; // 0 start, 1 justify, 2 center, 3 end.
    hyphenation: boolean;
    // Each justification range as exact source values: '75%', '99.9999%', '-0.4%'.
    wordSpacing: CompositionRange;
    glyphScaling: CompositionRange;
    letterSpacing: CompositionRange;
    protrusion: boolean;
    outcome: number;
    revealable: number;
    origins: { from: number; to: number }[];
};
export type CompositionRange = { min: string; desired: string; max: string };
export type ExactInches = { numerator: string; denominator: string };
export type SignedInches = ExactInches & { negative: boolean };
export type GraphicChange = {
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
// Composition properties by their value-matrix paths, in wire order
// (protocol/editor_app.json compositionFields; tools/editor_protocol.py --check verifies this
// copy). Indices address the decoded scopes/origins arrays and specified/mixed masks; intentions
// name the field and give a limit as its exact source value, such as '50%' or '0.002em'.
export const COMPOSITION_FIELDS = [
    'objective',
    'align',
    'hyphenate',
    'word-spacing',
    'word-spacing.min',
    'word-spacing.desired',
    'word-spacing.max',
    'glyph-scaling',
    'glyph-scaling.min',
    'glyph-scaling.desired',
    'glyph-scaling.max',
    'letter-spacing',
    'letter-spacing.min',
    'letter-spacing.desired',
    'letter-spacing.max',
    'protrusion',
    'scoring',
    'scoring.line-penalty',
    'scoring.auto-hyphen-penalty',
] as const;
export type CompositionField = Exclude<
    (typeof COMPOSITION_FIELDS)[number],
    'word-spacing' | 'glyph-scaling' | 'letter-spacing' | 'scoring'
>;
export const compositionIndex = (field: CompositionField): number =>
    COMPOSITION_FIELDS.indexOf(field);
export type FrameField = 'x' | 'y' | 'width' | 'height' | 'inset' | 'gutter';
export type TextStyleField =
    | 'font-family'
    | 'font-size'
    | 'language'
    | 'font-weight'
    | 'italic'
    | 'underline'
    | 'overline'
    | 'color'
    // OpenType (LANGUAGE_12 §6): each sent as its spelling, `small`, `false`, `[1, 3]`.
    | 'caps'
    | 'figures'
    | 'figure-spacing'
    | 'ligatures'
    | 'discretionary-ligatures'
    | 'kerning'
    | 'fractions'
    | 'ordinals'
    | 'swash'
    | 'stylistic-sets'
    // Fixed letter spacing, sent as its spelling, `0.05em`.
    | 'tracking'
    // Maths' face, a family name (LANGUAGE_12 §6).
    | 'math-font'
    // A strike, sent as its spelling: `true`, `false` or a line, `(paint: rust, dash: [3pt, 2pt])`.
    | 'strike'
    // Which of the text's paints print over what is under them: `none`, `fill`, `stroke`, `both`.
    | 'overprint'
    // The glyphs' outlines stroked, sent as its spelling: `none`, a paint or a line,
    // `(paint: rust, width: 0.5pt, join: round)`.
    | 'text-stroke';
export type PublishingChange =
    | { kind: 'style-preset'; style: string; preset: number }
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
          value?: number | string;
      }
    | {
          kind: 'style-property';
          style: string;
          field: TextStyleField;
          inherit: boolean;
          value?: ExactInches;
          text?: string;
          boolean?: boolean;
      }
    | { kind: 'text-style' | 'paragraph-style'; target: string[]; style: string }
    | {
          kind: 'style-paragraph';
          style: string;
          field:
              | 'leading'
              | 'space-before'
              | 'space-after'
              | 'composer'
              | 'break-before'
              | 'keep-with-next'
              | 'orphans'
              | 'widows'
              | 'drop-cap'
              | 'start-indent'
              | 'first-indent'
              | 'end-indent'
              | 'split'
              | 'split-gutter'
              | 'span'
              | 'first-line-style'
              | 'baseline-grid-align';
          inherit: boolean;
          /** A first-line style's name (LANGUAGE_12 §4), a declared style. */
          name?: string;
          value?: ExactInches;
          /** A first-line indent's sign: it hangs the first line back toward the start edge. */
          negative?: boolean;
          composer?: 'line' | 'paragraph';
          breakBefore?: 'none' | 'column' | 'frame' | 'page' | 'left' | 'right';
          keepWithNext?: boolean;
          count?: number;
      }
    | { kind: 'story-style'; story: string; style: string }
    | { kind: 'story-composer'; story: string; composer: 'paragraph' | 'line' }
    | { kind: 'value-set'; value: string; expression: string }
    // One input of a use, its node `#N` (LANGUAGE_12 §3): the value's expression, '' the default.
    | { kind: 'use-input'; use: string; input: string; expression: string }
    | { kind: 'font-add'; family: string; face: string; path: string }
    | { kind: 'value-fix'; starts: number[] }
    | { kind: 'frame-geometry'; frame: string; values: Partial<Record<FrameField, ExactInches>> }
    // `column-balance` (LANGUAGE_12 §5): true writes it, false removes it.
    | { kind: 'frame-properties'; frame: string; columns: number; columnBalance: boolean }
    | {
          kind: 'page-tree';
          action: TreeAction;
          ids: string[];
          target?: string;
          before?: string;
          name?: string;
          dx?: SignedInches;
          dy?: SignedInches;
          // `set`: one group field and its value; null removes the field. A shadow's or a
          // glow's value is that of `part`.
          field?: TreeField;
          value?: TreeValue;
          part?: ShadePart;
      }
    // `\document(non-printing: [...])`: bit k for document layer k, none removes the field.
    | { kind: 'non-printing'; value: number }
    | { kind: 'frame-thread'; story: string; order: string[] }
    | { kind: 'page-order'; order: string[] }
    // A declared page's or a flow's `decorations:`, artwork names in paint order.
    | { kind: 'owner-decorations'; owner: string; decorations: string[] }
    | {
          kind: 'frame-create';
          frame: string;
          pageId: string;
          story: string;
          after: string;
          values: Record<FrameField, ExactInches>;
          columns: number;
      }
    | {
          kind: 'frame-auto';
          pageId: string;
          story: string;
          after: string;
          values: Record<FrameField, ExactInches>;
          columns: number;
      }
    | { kind: 'frame-fit'; frame: string; action: 'fit' | 'extend' }
    | {
          kind: 'flow-set';
          flow: string;
          field: FlowField;
          value?: ExactInches;
          columns?: number;
          // `column-balance` only: true writes it, false removes it.
          balance?: boolean;
      }
    | { kind: 'label-rename'; from: string; to: string }
    | { kind: 'figure-set'; figure: number; field: FigureField; value: string }
    | { kind: 'document-identity'; field: IdentityField; value: string }
    | { kind: 'page-numbering'; owner: string; field: 'numbering' | 'start'; value: string }
    // A running head or the page count at the end of an artwork frame's text (LANGUAGE_12 §8);
    // frame '' is the artwork's first text frame, level 0 any heading.
    | {
          kind: 'decoration-field';
          artwork: string;
          frame: string;
          field: 'running-head' | 'page-count';
          level?: number;
          which?: '' | 'first' | 'last';
          show?: 'label' | 'number' | 'title';
      }
    | {
          kind: 'counter-style';
          element: 'heading' | 'figure' | 'list';
          level: number;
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
          corner?: BoxCorner; // One corner of a `corner` change (protocol 126).
      }
    | { kind: 'page-create'; pageId: string };
/** A part of a drawn shape's stroke the inspector writes (LANGUAGE_12 §5). */
// A shape's stroke part, its overprint, or its paint as CMYK, `80 10 0 20` (LANGUAGE_12 §5).
export type StrokePart =
    | 'width'
    | 'dash'
    | 'cap'
    | 'join'
    | 'align'
    | 'start'
    | 'end'
    | 'overprint'
    | 'cmyk'
    | 'wrap'
    | 'wrap-gap'
    | 'wrap-side';
export type TreeAction =
    | 'move'
    | 'group'
    | 'ungroup'
    | 'rename'
    | 'translate'
    | 'delete'
    | 'front'
    | 'back'
    | 'set'
    | 'materialize'
    | 'copy'
    // ids[0] painted through artwork `name`, or `value: null` to take the mask away.
    | 'mask'
    // Master page ids[0]'s content and own decorations copied into page `target`.
    | 'page-copy'
    // Artwork `name`, page `target`'s last decoration, copied into the page.
    | 'detach';
export type TreeField =
    | 'position'
    | 'rotation'
    | 'scale'
    | 'origin'
    | 'clip'
    | 'mask'
    | 'opacity'
    | 'matrix'
    | 'box'
    | 'fit'
    | 'content-align'
    | 'blend'
    | 'shadow'
    | 'glow'
    | 'feather'
    | 'wrap'
    | 'wrap-gap'
    | 'wrap-side'
    // x's skew in degrees, an exact ratio (LANGUAGE_12 §5; protocol 115).
    | 'skew'
    // A group's arrangement (LANGUAGE_12 §5; protocol 117): row, column or grid; a grid's columns
    // or rows, a whole number; the gap, a length.
    | 'arrange'
    | 'columns'
    | 'rows'
    | 'gap';
export type TreeValue =
    | null
    | true // An effect added with its defaults.
    | string // A shape or `bounds`, an artwork, a fit or a position; an effect's paint by name.
    | SignedInches // A rotation or an opacity, as an exact ratio; an effect's blur or opacity.
    | SignedInches[] // A translation, an origin, a scale or a group's width and height.
    | { rect: SignedInches[] }
    | { rgb: number[] }; // An effect's paint as (r:, g:, b:).
/** A shadow's or a glow's part (LANGUAGE_12 §5), or `effect`, the option itself. */
export type ShadePart = 'paint' | 'offset' | 'blur' | 'opacity' | 'effect';
/** A group's shadow or glow as the graph merged it over the defaults. */
export type ShadeValues = {
    paint: number[]; // sRGB
    offset: SignedInches[];
    blur: SignedInches;
    opacity: SignedInches;
};
export type FigureField = 'width' | 'height' | 'alt' | 'label' | 'anchor' | 'align' | 'span';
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
export const FLOW_FIELDS: FlowField[] = [
    'width',
    'height',
    'margin.top',
    'margin.right',
    'margin.bottom',
    'margin.left',
    'gutter',
    'columns',
    'column-balance',
    'bleed.top',
    'bleed.right',
    'bleed.bottom',
    'bleed.left',
    'size',
];
// The named papers `size:` takes (LANGUAGE_12 §7), in the wire's order 1 to 8 (0 removes it).
export const PAPER_SIZES = ['a3', 'a4', 'a5', 'a6', 'b5', 'letter', 'legal', 'tabloid'] as const;
export type PublishingState = {
    version: 1;
    outcome: number;
    origin: { start: number; length: number };
    // The document's identity, from \document (LANGUAGE_12 §7); keywords joined with ", ".
    // Its CMYK profile's project path (LANGUAGE_12 §5), empty for device CMYK.
    identity?: {
        title: string;
        author: string;
        description: string;
        keywords: string;
        cmykProfile: string;
    };
    // \document(layers: [...]) bottom first, each with whether non-printing: lists it.
    documentLayers: { name: string; nonPrinting: boolean }[];
    // \document(baseline-grid:, baseline-grid-start:) (LANGUAGE_12 §4): a zero increment is none.
    baselineGrid?: { increment: ExactInches; start: ExactInches };
    // \document(paper:) (LANGUAGE_12 §5): the preview's paper colour, 0xRRGGBB, and its name
    // when it is one; absent without one (white).
    paper?: { rgb: number; name: string };
    pages: {
        id: string;
        width: ExactInches;
        height: ExactInches;
        // Each edge from the trim, top, right, bottom, left (LANGUAGE_12 §7).
        bleed: ExactInches[];
        slug: ExactInches[];
        // Generated occurrence `occurrence` of `flow`; null/0 for declared pages.
        flow: number | null;
        occurrence: number;
        // A page written in a paginate's text: that paginate, and whether it paints its
        // decorations for want of its own. Null/false otherwise.
        written: number | null;
        inherits: boolean;
        side: 'left' | 'right' | null; // With a binding.
        // What a break made of it (LANGUAGE_12 §7): a page a `break-before` page break opens
        // (it takes first: decorations), or a blank page a side break or a root spread inserts,
        // which carries nothing and is never source.
        opening: 'opened' | 'blank' | null;
        // A page of a spread (LANGUAGE_12 §7): its first, or one after it; the canvas shows a
        // spread's pages side by side.
        spread: 'first' | 'next' | null;
        // Its label (LANGUAGE_12 §7), and its producer's numbering: and start: as written.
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
        // Its stroke: whether it paints one, how it is written, its width and its parts' words.
        stroke: {
            painted: boolean;
            form: 'none' | 'paint' | 'record' | 'named' | 'edges';
            width: SignedInches;
            cap: 'butt' | 'round' | 'square';
            join: 'miter' | 'round' | 'bevel';
            align: 'center' | 'inside' | 'outside';
            start: 'none' | 'arrow' | 'triangle' | 'circle' | 'bar';
            end: 'none' | 'arrow' | 'triangle' | 'circle' | 'bar';
            dash: 'solid' | 'dashed' | 'dotted' | 'custom';
        };
        // Print colour (LANGUAGE_12 §5): which paints overprint, its fill's ink (a line's
        // stroke's), and a CMYK ink's shares in hundredths of a percent.
        overprint: 'none' | 'fill' | 'stroke' | 'both';
        ink: 'rgb' | 'gray' | 'cmyk' | 'lab' | 'spot' | 'registration';
        cmyk: number[] | null;
        wrap: 'none' | 'bounds' | 'jump' | 'jump-column' | 'outline';
        wrapSide: 'largest' | 'left' | 'right' | 'towards-spine' | 'away-from-spine' | 'both';
        wrapGap: string;
    }[];
    instances: {
        page: number;
        item: number;
        lengths: ExactInches[];
        paint: number;
        style: number | null;
    }[];
    stories: {
        id: string;
        firstFrame: number | null;
        composer: 'paragraph' | 'line';
        style: number | null;
        flow: number | null;
    }[];
    styles: {
        // `#N` (or `library.#N`) for a `for:` style with no name of its own.
        id: string;
        base: number | null;
        // Its `for:` selector: the command it styles by default, and the options naming it.
        for: { command: string; level: number | null; kind: string | null } | null;
        paragraph: {
            specified: number;
            lengths: ExactInches[];
            composer: 'line' | 'paragraph';
            breakBefore: 'none' | 'column' | 'frame' | 'page' | 'left' | 'right';
            keepWithNext: boolean;
            orphans: number;
            widows: number;
        };
        // The paragraph box properties it sets (LANGUAGE_12 §6).
        box: ('fill' | 'stroke' | 'corner' | 'inset' | 'box-width')[];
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
        // `vertical-align` (protocol 113): where its composed text stands in its box.
        verticalAlign: 'top' | 'center' | 'bottom' | 'justify';
        // `first-baseline` (protocol 113), and its length when it is one (else zero).
        firstBaseline: 'ascent' | 'cap-height' | 'x-height' | 'leading' | 'length';
        firstBaselineLength: ExactInches & { negative: false };
        // Auto-size (`grow`, protocol 124): null for a height written; otherwise its height (and
        // with up its y) are derived from its text, read-only.
        grow: 'down' | 'up' | null;
        // `shape:` (LANGUAGE_12 §5): its kind, and a declared outline's index into `shapes`.
        // Text on a path (T1): `along` a declared outline or another call, and its side.
        frameShape: {
            kind: 'ellipse' | 'rectangle' | 'named' | 'other' | 'along' | 'along-other';
            outline: number | null;
            bottom: boolean;
            align: 'baseline' | 'center' | 'ascender' | 'descender'; // `path-align` (protocol 93).
            effect: 'rainbow' | 'skew' | 'ribbon' | 'stair' | 'gravity'; // `path-effect` (93).
            offset: [string, string]; // Its bounds' start from x and y, Q31.32 inches.
        } | null;
        paint: number;
        node: number | null;
        lengths: (ExactInches & { negative: false })[];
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
        artwork?: number; // The artwork an instance places, as an owner row.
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
    // Artworks' inputs (LANGUAGE_12 §3, protocol 123): the artwork's owner row, the default as
    // written (the type a required one names), '' when too long to edit here.
    inputs: {
        owner: number;
        id: string;
        kind: 'length' | 'color' | 'paint';
        required: boolean;
        text: string;
    }[];
    // What each use gives its artwork's inputs: the use's node, the input's row, the value's
    // bytes in source and its text, '' when too long to edit here.
    useArguments: { node: number; input: number; start: number; length: number; text: string }[];
};
export type GroupValues = {
    position: SignedInches[] | null;
    origin: SignedInches[] | null;
    rotation: SignedInches | null;
    scale: SignedInches[] | null;
    opacity: SignedInches | null;
    clipId: string;
    maskId: string;
    clipRect: SignedInches[] | null;
    clipBounds: boolean; // `clip: bounds`: the group's own box.
    clipOutline: boolean; // `clip: outline`: its children's combined outline (protocol 117).
    box: SignedInches[] | null; // A group's width and height.
    fit: GroupFit | null;
    contentAlign: ContentAlign; // Meaningful with a fit; `center` otherwise.
    blend: BlendMode | null; // How the finished group composites; null for normal.
    shadow: ShadeValues | null;
    glow: ShadeValues | null;
    feather: SignedInches | null; // A feather's length.
    // A group's text wrap (W2c), as a graphic's: none, around what it shows, or jumps; its side;
    // its gap in points, '' for none, 'edges' when written by edge. A leaf's are its row's.
    wrap: 'none' | 'bounds' | 'jump' | 'jump-column' | 'outline';
    wrapSide: 'largest' | 'left' | 'right' | 'towards-spine' | 'away-from-spine' | 'both';
    wrapGap: string;
    // How a group arranges its children (LANGUAGE_12 §5, protocol 117), a grid's count and the
    // gap; `arranged`: this node's place is its group's arrangement, so it does not move alone.
    arrange: 'none' | 'row' | 'column' | 'grid';
    columns: number | null;
    rows: number | null;
    gap: SignedInches | null;
    arranged: boolean;
};
/** A paint as a box's inspector shows it: none, written otherwise than by a name, or a
 * built-in colour or shared value (an index into values) by its name. */
export type BoxPaint =
    | { kind: 'none' }
    | { kind: 'written' }
    | { kind: 'named'; name?: string; value?: number };
/** A box's edges, clockwise from the top (LANGUAGE_12 §12). */
export type BoxEdge = 'top' | 'right' | 'bottom' | 'left';
/** One edge of a box's stroke by edge: how it is written, its paint, and its width when it
 * paints. */
export type EdgeValues = {
    edge: BoxEdge;
    form: 'none' | 'paint' | 'record' | 'named';
    paint: BoxPaint;
    width: SignedInches | null;
};
/** A frame's own paint and a frame's or rectangle's corner (LANGUAGE_12 §5), and its stroke's
 * edges when it is stroked by edge (§12). */
export type BoxValues = {
    fill: BoxPaint;
    stroke: BoxPaint;
    strokeForm: 'none' | 'paint' | 'record' | 'named' | 'edges';
    strokeWidth: SignedInches | null;
    corner: 'none' | 'length' | 'record';
    radius: SignedInches | null;
    // Each corner's radius, top-left, top-right, bottom-right, bottom-left, when one is written
    // (protocol 126), and what the box takes from its object style (§6), not written on it.
    radii: SignedInches[] | null;
    styled: { fill: boolean; stroke: boolean; corner: boolean };
    edges: EdgeValues[] | null;
};
/** A box's corners, clockwise from the top left (LANGUAGE_12 §5). */
export type BoxCorner = 'top-left' | 'top-right' | 'bottom-right' | 'bottom-left';
/** The box option the frame and shape inspectors write (LANGUAGE_12 §5): `edge-paint` and
 * `edge-width` with the edge they change. */
export type BoxField =
    | 'fill'
    | 'stroke'
    | 'stroke-width'
    | 'corner'
    | 'edge-paint'
    | 'edge-width'
    | 'inset'
    | 'box-width'
    | 'shape'
    | 'path-side'
    | 'path-align'
    | 'path-effect'
    | 'vertical-align'
    | 'first-baseline'
    // A frame's `column-rule:` as a colour's name, or none (protocol 115).
    | 'column-rule';
export type GroupFit = 'contain' | 'cover' | 'stretch';
/** A group's blend mode (LANGUAGE_12 §5), normal aside: the modes PDF and CSS share. */
export const BLEND_MODES = [
    'multiply',
    'screen',
    'overlay',
    'darken',
    'lighten',
    'color-dodge',
    'color-burn',
    'hard-light',
    'soft-light',
    'difference',
    'exclusion',
    'hue',
    'saturation',
    'color',
    'luminosity',
] as const;
export type BlendMode = (typeof BLEND_MODES)[number];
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
export type ProofRequest =
    | { kind: 'preflight' }
    | { kind: 'pdf' }
    | { kind: 'svg'; page: number }
    // PDF/X-4 (protocol 128), made at `time`, whole seconds since 1970 UTC.
    | { kind: 'pdfx'; time: number };
// Why PDF/X-4 export refused: each reason's problem code (3225 to 3234) and its place in the
// source as UTF-16 offsets, null where it has none (LIVE_PUBLISHING "PDF/X-4").
export type PdfxRefusal = { code: number; from: number | null; to: number | null }[];
// What PDF/X-4 export wrote with a warning (4020, an ICC profile of version 4.3 or 4.4): each one's
// place, as a refusal's, and the profile's ICC version, "4.3" or "4.4".
export type PdfxWarnings = {
    code: number;
    from: number | null;
    to: number | null;
    version: string;
}[];
export type Preflight = { pages: number; blocked: number; flags: number[] };
export type FlowState = {
    outcome: 'ready' | 'unplaceable' | 'limit' | 'search';
    failed: number | null;
    passes: number;
    unplaced: number;
};
const FIT_REFUSALS: Record<string, string> = {
    'no-frame': 'Select a source frame. Generated frames and repeated text cannot be fitted.',
    generated:
        'The last frame sits on a generated page, which has no declaration to copy. Move it to an explicit page.',
    'no-text':
        'The last frame of this thread receives no text at any height: earlier frames already hold it.',
    'no-room':
        'The text does not fit even at the tallest height this page allows. Source unchanged; try Extend to fit or a wider frame.',
    'page-bound': 'The text is still overset after 16 added pages. Nothing was added.',
    'page-ceiling':
        'The text is still overset at the most pages a page number can count. Nothing was added.',
    composition:
        'A proposed layout did not compose (see Problems), so nothing was changed. Choosing the line composer can repair a search limit.',
    unauthorized: 'Trust this document first: measuring it runs its scripts.',
    source: 'A value this action must change holds a comment or an unsupported form. Edit it in Source.',
    work: 'Measuring reached its composition limit. Nothing was changed.',
    stale: 'The document changed while measuring. Nothing was changed; try again.',
};
export function treeRefusal(reason: string) {
    return (
        (
            {
                unknown: 'That layer no longer exists; nothing changed.',
                derived:
                    "This row is derived: a paginate's text, a decoration or its repeated text. Edit the paginate, the artwork or the decorations list; nothing changed.",
                'not-group': 'That action needs a group; nothing changed.',
                'cross-owner':
                    'That target is on another page or another occurrence; nothing changed.',
                cycle: 'A group cannot move into itself; nothing changed.',
                'not-siblings': 'Select direct siblings of one parent; nothing changed.',
                noncontiguous:
                    'Something paints between these siblings, and grouping would restack it. Select a contiguous run; nothing changed.',
                ancestor: 'Select a group or its members, not both; nothing changed.',
                duplicate: 'A layer was selected twice; nothing changed.',
                depth: 'Groups nest at most 16 levels; nothing changed.',
                referenced:
                    'Story text names this artwork, where no rename reaches; rename it in Source. Nothing changed.',
                'name-invalid': 'That is not a valid name; nothing changed.',
                'name-taken': 'Another object or group has that name; nothing changed.',
                comment: 'A comment sits in the source this would replace; nothing changed.',
                geometry: 'A member would leave the page geometry; nothing moved.',
                empty: 'Select a layer first; nothing changed.',
                stale: 'The document changed first; nothing changed.',
                effect: 'This group has a transform, clip, mask or opacity with no flat form, or the field cannot apply here; nothing changed.',
                relationship:
                    'This field reads a shared value, or its place is a box of its page (area:). Change that in Source, or use a fixed value here; nothing changed.',
                'value-invalid':
                    'That definition does not resolve: check its names, kinds and every field that reads it. Nothing changed.',
                coordinates:
                    'These two places differ by more than a translation, so the object would change appearance; nothing changed.',
                'shared-clip':
                    'This move would have to edit a shape other objects may use. Edit the shape in Source or give the object its own clip; nothing changed.',
                'not-shared':
                    'Only a shared object of this paginate, on an occurrence that exists, can be overridden, and only an image crops or fits; nothing changed.',
                'no-fit':
                    'No group fits this image in proportion (contain or cover), so there is nothing to write once; nothing changed.',
                included:
                    'In a book this edit is made in the file that holds it, or in Source: another file opens from File → Dependencies. Nothing changed.',
                'not-copyable':
                    'A copy here would need what only its source can say: an artwork input, a use with inputs or a body, a story of its own, a declared command, or decorations by page. Copy it in Source; nothing changed.',
                'decoration-order':
                    'A later decoration paints over this one. Detach that one first; nothing changed.',
                layered:
                    'This object names its layer itself, so a group around it would hide that. Put it in a group in Source; nothing changed.',
            } as Record<string, string>
        )[reason] ?? 'The page tree refused this action; nothing changed.'
    );
}
// A book context's two project paths (relative, `.litryn`, no `.` or `..` part), distinct.
export function validBook(value: unknown): value is { main: string; path: string } {
    const path = (p: unknown) =>
        typeof p === 'string' &&
        p.length < 256 &&
        /^[A-Za-z0-9._-]+(?:\/[A-Za-z0-9._-]+)*\.litryn$/.test(p) &&
        !p.split('/').some((part) => part === '.' || part === '..');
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
// Why a visual edit was refused, when the native session names it; Source holds the bytes.
export function editRefusal(reason: string) {
    return reason === 'cell-boundary'
        ? "An edit stops at a table cell's edge: the bytes between the cells are selected in Source, where cells are joined or moved."
        : 'This edit was refused; source remains available.';
}
export function fitRefusal(outcome: string) {
    return FIT_REFUSALS[outcome] ?? 'This action was refused; source remains available.';
}
export type Snapshot = {
    flow: FlowState;
    fit?: { outcome: string; added: number; probes: number };
    treeRefusal?: string | null;
    // A refused visual edit's named reason: 'cell-boundary', across a table cell's edge.
    editRefusal?: string | null;
    // A refused Open with files: the path of the file the session refused.
    refusedFile?: string | null;
    // A refused image tool's file, supply or Open with files: its image file's problem code.
    imageRefusal?: number | null;
    commandSchema?: string | null;
    outline?: string | null;
    explanation?: string | null;
    libraryGeneration?: number;
    // The book this document is one file of (LANGUAGE_12 §7): its main file's project path and
    // this file's; null when it is a book's main file or no book's.
    book?: { main: string; path: string } | null;
    resource?: { sha256: string; bytes: string } | null;
    preflight?: Preflight | null;
    proof?: string | null;
    pdfxRefusal?: PdfxRefusal | null;
    pdfxWarnings?: PdfxWarnings | null;
    proofPublication?: string;
    selectedStory?: string | null;
    publishing?: PublishingState | null;
    clipboard?: string | null;
    compositionView?: string;
    commandCpuUs: number;
    liveBytes: string;
    peakBytes: string;
    policies: unknown;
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
        searchUsed: number[];
        exhausted: number;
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
    problems: Problem[];
    format: FormatInfo;
    postSelection: null | { from: number; to: number };
    document: string;
    revision: string;
    content: string;
    ackRevision: string;
    projection: string;
    source: string;
    // Changes whenever the project's files do; recovery reads them again then.
    filesGeneration?: number;
    recoveryFiles?: { path: string; bytes: string }[] | null;
    projectProfile?: string | null;
    projectError?: string;
    project?: string;
    highWater: string;
    cursor: number;
    steps: number;
    truncated: number;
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
    savedRevision: string;
    exportedRevision: string;
};
export type SourceChange = { from: number; to: number; text: string };

// These identities have different owners. A publication never
// advances the source revision or grants permission to edit it.
export type SourceIdentity = Pick<Snapshot, 'document' | 'revision'>;
export type PublicationIdentity = SourceIdentity & { publication: string };
export type CommandOutcome = Pick<Snapshot, 'status' | 'committed' | 'ackRevision'>;
export type RenderOutcome = Pick<Snapshot, 'phase' | 'renderStatus' | 'artifact'>;

const U64_MAX = (1n << 64n) - 1n;
export function decimalIdentity(value: unknown): value is string {
    return typeof value === 'string' && /^\d{1,20}$/.test(value) && BigInt(value) <= U64_MAX;
}

/** Validate authority-bearing JSON before it enters session state. Diagnostic
 * payloads remain observations; they are never permission or source authority. */
// Canonical base64 text: whole quanta of the alphabet, `=` only as one quantum's padding. Checked
// without a pattern that backtracks per quantum, which overflows the regular expression stack on
// a file of a few megabytes.
function base64Text(value: string) {
    const body = value.endsWith('==')
        ? value.slice(0, -2)
        : value.endsWith('=')
          ? value.slice(0, -1)
          : value;
    return value.length % 4 === 0 && !/[^A-Za-z0-9+/]/.test(body);
}

export function parseSnapshot(value: unknown): Snapshot {
    if (!value || typeof value !== 'object') throw Error('Malformed editor snapshot');
    const item = value as Record<string, unknown>;
    if (item.proofPublication !== undefined && !decimalIdentity(item.proofPublication))
        throw Error('Invalid proof publication');
    if (item.preflight !== undefined && item.preflight !== null) {
        const report = item.preflight as Preflight;
        if (
            !Number.isInteger(report.pages) ||
            report.pages < 0 ||
            !Array.isArray(report.flags) ||
            report.flags.some((flag) => !Number.isInteger(flag) || flag < 0 || flag > 15) ||
            report.blocked !== report.flags.filter((flag) => flag !== 0).length ||
            item.status !== 0 ||
            !decimalIdentity(item.proofPublication)
        )
            throw Error('Invalid native preflight report');
    }
    if (item.proof !== undefined && item.proof !== null) {
        const proof = item.proof;
        if (
            typeof proof !== 'string' ||
            proof.length < 12 ||
            proof.length % 4 !== 0 ||
            /[^A-Za-z0-9+/]/.test(proof.replace(/={1,2}$/, '')) ||
            item.status !== 0 ||
            !decimalIdentity(item.proofPublication)
        )
            throw Error('Invalid native proof bytes');
        const size =
            (proof.length / 4) * 3 - (proof.endsWith('==') ? 2 : proof.endsWith('=') ? 1 : 0);
    }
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
        !['ready', 'unplaceable', 'limit', 'search'].includes(flow.outcome) ||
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
    for (const key of ['status', 'phase', 'renderStatus', 'cursor', 'steps']) {
        if (!Number.isSafeInteger(item[key]) || Number(item[key]) < 0)
            throw Error(`Invalid snapshot count: ${key}`);
    }
    for (const key of ['projection', 'source', 'name', 'preview']) {
        if (typeof item[key] !== 'string') throw Error(`Invalid snapshot text: ${key}`);
    }
    if (
        item.clipboard !== undefined &&
        item.clipboard !== null &&
        (typeof item.clipboard !== 'string' || !item.clipboard.isWellFormed())
    )
        throw Error('Invalid native clipboard text');
    if (
        item.filesGeneration !== undefined &&
        (!Number.isSafeInteger(item.filesGeneration) || Number(item.filesGeneration) < 0)
    )
        throw Error('Invalid files generation');
    if (
        item.editRefusal !== undefined &&
        item.editRefusal !== null &&
        item.editRefusal !== 'cell-boundary'
    )
        throw Error('Invalid edit refusal');
    if (
        item.imageRefusal !== undefined &&
        item.imageRefusal !== null &&
        (!Number.isSafeInteger(item.imageRefusal) ||
            Number(item.imageRefusal) < 3000 ||
            Number(item.imageRefusal) >= 4000)
    )
        throw Error('Invalid image refusal');
    if (
        item.refusedFile !== undefined &&
        item.refusedFile !== null &&
        (typeof item.refusedFile !== 'string' ||
            !item.refusedFile.length ||
            item.refusedFile.length > 255)
    )
        throw Error('Invalid refused file');
    if (item.recoveryFiles !== undefined && item.recoveryFiles !== null) {
        if (!Array.isArray(item.recoveryFiles)) throw Error('Invalid recovery files');
        const paths = new Set<string>();
        for (const entry of item.recoveryFiles) {
            if (
                !entry ||
                typeof entry.path !== 'string' ||
                !entry.path.length ||
                entry.path.length > 255 ||
                paths.has(entry.path) ||
                typeof entry.bytes !== 'string' ||
                !entry.bytes.length ||
                !base64Text(entry.bytes)
            )
                throw Error('Invalid recovery file');
            paths.add(entry.path);
        }
    }
    // A project has no ceiling (ROADMAP D11), as the host's PROJECT_LIMIT says: a print TIFF alone
    // is often larger than the former 8 MiB.
    for (const [key, limit] of [
        ['project', Number.MAX_SAFE_INTEGER],
        ['projectProfile', 87384],
    ] as const) {
        const value = item[key];
        if (
            value !== undefined &&
            !(key === 'projectProfile' && value === null) &&
            (typeof value !== 'string' || value.length > limit || !base64Text(value))
        )
            throw Error('Invalid project snapshot bytes: ' + key);
    }
    if (item.book !== undefined && item.book !== null && !validBook(item.book))
        throw Error('Invalid book context');
    if (
        item.projectError !== undefined &&
        (typeof item.projectError !== 'string' || item.projectError.length > 512)
    )
        throw Error('Invalid project availability diagnostic');
    if (
        !item.protocols ||
        typeof item.protocols !== 'object' ||
        (item.protocols as Record<string, unknown>).app !== 7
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
