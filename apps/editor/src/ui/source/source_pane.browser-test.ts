import { bracketMatching, syntaxHighlighting } from '@codemirror/language';
import { openSearchPanel, search, SearchQuery, setSearchQuery } from '@codemirror/search';
import { EditorSelection, EditorState } from '@codemirror/state';
import { drawSelection, EditorView, highlightActiveLine } from '@codemirror/view';
import { assert, test } from '../../testing/browser_harness';
import { sourceBlink, sourceHighlight, sourceTheme } from './highlight';
import './source_pane.css';

type Rgba = [number, number, number, number];

/** A computed colour as red, green, blue (0–255) and alpha (0–1). */
function rgba(text: string): Rgba {
    const parts = text.match(/[\d.]+/g)?.map(Number) ?? [];
    if (parts.length < 3) throw Error(`Not a computed colour: ${text}`);
    return [parts[0]!, parts[1]!, parts[2]!, parts[3] ?? 1];
}
/** `top` painted over the opaque `under`. */
const over = (top: Rgba, under: Rgba): Rgba =>
    [0, 1, 2].map((i) => top[i]! * top[3] + under[i]! * (1 - top[3])).concat(1) as Rgba;
const luminance = ([r, g, b]: Rgba) => {
    const linear = (c: number) => {
        const s = c / 255;
        return s <= 0.03928 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
    };
    return 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b);
};
/** The WCAG contrast ratio of two opaque colours. */
function contrast(a: Rgba, b: Rgba) {
    const [hi, lo] = [luminance(a), luminance(b)].sort((x, y) => y - x);
    return (hi! + 0.05) / (lo! + 0.05);
}
const frame = () => new Promise((resolve) => requestAnimationFrame(resolve));
const background = (el: Element) => rgba(getComputedStyle(el).backgroundColor);

/** A token's colour as the pane resolves it. */
function token(pane: HTMLElement, name: string) {
    const probe = document.createElement('span');
    probe.style.color = `var(${name})`;
    pane.append(probe);
    const colour = rgba(getComputedStyle(probe).color);
    probe.remove();
    return colour;
}

/** The source editor as the pane draws it: a selected word, the caret after `(` (its bracket
 * matched) and find's matches of "line". */
function sourceEditor(root: HTMLElement) {
    const pane = document.createElement('section');
    pane.className = 'source-pane';
    const host = document.createElement('div');
    host.className = 'source-pane__editor';
    pane.append(host);
    root.append(pane);
    const doc = '\\style(basic, size: 12pt) % note\n(word "text" 12)\nlast line';
    const view = new EditorView({
        state: EditorState.create({
            doc,
            selection: EditorSelection.create([
                EditorSelection.range(doc.indexOf('word'), doc.indexOf('word') + 4),
                EditorSelection.cursor(doc.indexOf('(') + 1),
            ]),
            extensions: [
                EditorState.allowMultipleSelections.of(true),
                drawSelection(),
                highlightActiveLine(),
                bracketMatching(),
                search({ top: true }),
                syntaxHighlighting(sourceHighlight),
                sourceTheme,
                sourceBlink,
            ],
        }),
        parent: host,
    });
    openSearchPanel(view);
    view.dispatch({ effects: setSearchQuery.of(new SearchQuery({ search: 'line' })) });
    view.focus();
    return { pane, host, view };
}

/** What text stands on: the pane, the active line, the selection, find's matches, brackets. */
function grounds(pane: HTMLElement, panel: Rgba): [string, Rgba][] {
    const t = (name: string) => token(pane, name);
    const active = over(t('--c-accent-wash'), panel);
    const selected = over(t('--x-select'), panel);
    return [
        ['the pane', panel],
        ['the active line', active],
        ['the selection', selected],
        ['the selection on the active line', over(t('--c-accent-wash'), selected)],
        ['an unfocused selection', over(t('--x-select-blur'), panel)],
        ['a find match', over(t('--x-find'), panel)],
        ['the selected find match', over(t('--x-find-current'), panel)],
        ['a matching bracket', over(t('--x-bracket'), active)],
        ['an unmatched bracket', over(t('--x-bracket-bad'), panel)],
    ];
}

/** The marks are the theme's, not CodeMirror's light defaults. */
function marksAreTheTheme(theme: string, view: EditorView, pane: HTMLElement) {
    const marks: [string, string][] = [
        ['.cm-matchingBracket', '--x-bracket'],
        ['.cm-selectionBackground', view.hasFocus ? '--x-select' : '--x-select-blur'],
        ['.cm-searchMatch', '--x-find'],
        ['.cm-activeLine', '--c-accent-wash'],
    ];
    for (const [selector, name] of marks) {
        const mark = view.dom.querySelector(selector);
        assert.ok(mark, `${theme}: ${selector} is drawn`);
        assert.equal(
            String(background(mark)),
            String(token(pane, name)),
            `${theme}: ${selector} is ${name}`,
        );
    }
}

test('the source caret and text keep their contrast over every mark, in both themes', async (root) => {
    const { pane, host, view } = sourceEditor(root);
    const html = document.documentElement;
    const before = html.dataset.theme;
    try {
        for (const theme of ['light', 'dark']) {
            html.dataset.theme = theme;
            view.requestMeasure();
            await frame();
            await frame();
            const panel = background(host);
            assert.equal(panel[3], 1, `${theme}: the pane's background is opaque`);
            const caret = view.dom.querySelector('.cm-cursor');
            assert.ok(caret, `${theme}: the caret is drawn`);
            const drawn = getComputedStyle(caret);
            const width = parseFloat(drawn.borderLeftWidth);
            assert.ok(width >= 2, `${theme}: the caret is ${width}px wide, at least 2px`);
            const line = over(token(pane, '--c-accent-wash'), panel);
            const ratio = contrast(rgba(drawn.borderLeftColor), line);
            assert.ok(ratio >= 3, `${theme}: caret contrast ${ratio.toFixed(2)}, at least 3`);
            for (const text of ['--c-fg', '--x-cmd', '--x-str', '--x-num', '--x-com'])
                for (const [where, ground] of grounds(pane, panel)) {
                    const r = contrast(token(pane, text), ground);
                    assert.ok(r >= 4.5, `${theme}: ${text} on ${where}: ${r.toFixed(2)}, ≥ 4.5`);
                }
            marksAreTheTheme(theme, view, pane);
        }
    } finally {
        if (before === undefined) delete html.dataset.theme;
        else html.dataset.theme = before;
        view.destroy();
    }
});

/** The cursor layer's running blink: its length and keyframes. */
function blink(view: EditorView) {
    const layer = view.dom.querySelector('.cm-cursorLayer')!;
    const animation = layer.getAnimations()[0] as CSSAnimation | undefined;
    return {
        name: getComputedStyle(layer).animationName,
        duration: getComputedStyle(layer).animationDuration,
        timing: getComputedStyle(layer).animationTimingFunction,
        frames: (animation?.effect as KeyframeEffect | undefined)
            ?.getKeyframes()
            .map((k) => `${Math.round(k.computedOffset * 1000) / 1000}:${k.opacity}`),
    };
}

test('the source caret blinks with a soft fade, solid for 500 ms from each move, or holds steady', async (root) => {
    // The test page may run in a window without the keyboard: the editor is told it has it.
    const hasFocus = document.hasFocus;
    document.hasFocus = () => true;
    const { view } = sourceEditor(root);
    const html = document.documentElement;
    try {
        view.contentDOM.blur();
        view.focus();
        await frame();
        assert.ok(view.hasFocus, 'the editor holds the keyboard');
        const running = blink(view);
        assert.equal(running.duration, '1.06s', 'a 1060 ms cycle');
        assert.equal(running.timing, 'ease-in-out', 'each step eases');
        assert.equal(
            String(running.frames),
            '0:1,0.475:1,0.55:0,0.925:0,1:1',
            'shown 503 ms, fades out, hidden, fades in',
        );
        // A move starts the cycle again, shown: after 400 ms of the cycle, a move puts it back
        // near its start.
        const layer = view.dom.querySelector('.cm-cursorLayer')!;
        const elapsed = () => Number(layer.getAnimations()[0]?.currentTime ?? NaN);
        await new Promise((resolve) => setTimeout(resolve, 400));
        assert.ok(elapsed() >= 350, `the cycle runs (${elapsed()} ms)`);
        view.dispatch({ selection: { anchor: 3 } });
        view.dispatch({ selection: { anchor: 4 } });
        await frame();
        assert.ok(elapsed() < 200, `a move starts the cycle again (${elapsed()} ms)`);
        html.dataset.caret = 'steady';
        await frame();
        assert.equal(blink(view).name, 'none', 'View › Steady Caret holds it steady');
    } finally {
        document.hasFocus = hasFocus;
        delete html.dataset.caret;
        view.destroy();
    }
});
