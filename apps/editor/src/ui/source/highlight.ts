// The source pane's colours: the syntax colours and the editor's own marks, from the design's
// tokens (ui/styles/tokens.css), so the light and dark themes both read them. CodeMirror's own
// marks are drawn for a light page (a black caret); these replace them. The caret and the drop
// cursor take the text's colour, wide enough to see; the selection, the active line, matching
// brackets and find's matches stand behind the text, which keeps 4.5:1 over each
// (ui/source/source_pane.browser-test.ts).
import { HighlightStyle } from '@codemirror/language';
import { drawSelection, EditorView } from '@codemirror/view';
import { tags } from '@lezer/highlight';

export const sourceHighlight = HighlightStyle.define([
    { tag: tags.keyword, color: 'var(--x-cmd)' },
    { tag: tags.comment, color: 'var(--x-com)' },
    { tag: tags.string, color: 'var(--x-str)' },
    { tag: tags.number, color: 'var(--x-num)' },
]);

const behind = (background: string, edge?: string) => ({
    background: `var(${background}) !important`,
    ...(edge ? { outline: `var(--line-width) solid var(${edge})` } : {}),
});

/** The caret's blink, as the page's (app/native_caret.js): over a 1060 ms cycle shown for 503 ms,
 * a soft fade out, hidden, a fade in. Typing holds it solid (`data-typing` on the root, set by the
 * editor's typing rest, core/typing_rest.ts); when typing rests the cycle starts again, shown. */
const BLINK = { '0%, 47.5%': { opacity: 1 }, '55%, 92.5%': { opacity: 0 }, '100%': { opacity: 1 } };
/** The cycle's length: CodeMirror's blink rate, which the smallest configured rate sets. */
export const sourceBlink = drawSelection({ cursorBlinkRate: 1060 });
const blinking = '&.cm-focused > .cm-scroller > .cm-cursorLayer';

export const sourceTheme = EditorView.theme({
    '.cm-cursor, .cm-dropCursor': {
        borderLeft: 'var(--caret-width) solid var(--c-fg) !important',
    },
    [blinking]: { animationTimingFunction: 'ease-in-out' },
    '@keyframes cm-blink': BLINK,
    '@keyframes cm-blink2': BLINK,
    // With reduced motion, or View › Animate Caret off, it blinks without a fade; View › Steady
    // Caret holds it steady, as typing does until it rests.
    '@media (prefers-reduced-motion: reduce)': {
        [blinking]: { animationTimingFunction: 'steps(1, end)' },
    },
    [`:root[data-caret-motion=off] ${blinking}`]: { animationTimingFunction: 'steps(1, end)' },
    [`:root[data-caret=steady] ${blinking}, :root[data-typing] ${blinking}`]: {
        animationName: 'none !important',
    },
    '.cm-selectionBackground': behind('--x-select-blur'),
    '&.cm-focused > .cm-scroller > .cm-selectionLayer .cm-selectionBackground':
        behind('--x-select'),
    '.cm-activeLine': behind('--c-accent-wash'),
    '.cm-activeLineGutter': behind('--c-hover'),
    '.cm-matchingBracket': behind('--x-bracket', '--x-bracket-edge'),
    '.cm-nonmatchingBracket': behind('--x-bracket-bad', '--x-bracket-bad-edge'),
    '.cm-searchMatch': behind('--x-find', '--x-find-edge'),
    '.cm-searchMatch.cm-searchMatch-selected': behind('--x-find-current', '--x-find-current-edge'),
});
