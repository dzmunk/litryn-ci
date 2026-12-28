// The page's first frame is index.html's own: the theme's ground and a start mark, from its inline
// style alone (the tokens' --c-bar and --c-fg-3, as tests/editor_load_browser.mjs checks). Its
// stylesheet applies at the end of the page, so it holds back no paint before it and the app's code
// runs after it. The shell lays out unseen behind the mark (`data-starting` on the root) and shows
// once complete, in one frame: with the first publication shown, or with the session or its pages
// saying why they could not be (docs/EDITOR_APP.md, Loading).

/** Shows the shell, laid out, in the next frame; once. */
export function revealShell() {
    const root = globalThis.document?.documentElement;
    if (!root?.hasAttribute('data-starting') || root.dataset.starting === 'failed') return;
    requestAnimationFrame(() => {
        if (!root.hasAttribute('data-starting') || root.dataset.starting === 'failed') return;
        root.removeAttribute('data-starting');
        performance.mark('litryn-revealed');
    });
}
