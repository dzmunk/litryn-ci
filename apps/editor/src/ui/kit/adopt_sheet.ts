// A stylesheet a lazily loaded part (or a development page) brings with it, adopted by the
// document when the part's module runs, before the part builds anything it styles: the shell's
// style.css carries only what the first view shows. Adopted sheets follow the document's own in
// the cascade.

/** Adopts `css` (a `./x.css?text` import) into the document. */
export function adoptSheet(css: string) {
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(css);
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet];
}
