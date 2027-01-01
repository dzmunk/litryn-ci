// A stylesheet a part the first view does not show (or a development page) brings with it, adopted
// by the document before the part builds anything it styles: when a lazily loaded part's module
// runs, or when a part built on first use is first built. The shell's style.css carries only what
// the first view shows. Adopted sheets follow the document's own in the cascade.
const adopted = new Set<string>();

/** Adopts `css` (a `./x.css?text` import) into the document, once. */
export function adoptSheet(css: string) {
    if (adopted.has(css)) return;
    adopted.add(css);
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(css);
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet];
}
