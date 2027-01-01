// Litryn's own interface icons: original strokes on a 16-unit grid, drawn for the editor's
// workspace (its tool rail, toolbars and panels). ui/kit/icons.ts draws each in a 16-unit frame;
// a name here is drawn in place of the Lucide icon of the same name.
export const GLYPHS: Record<string, string> = {
    brand: '<path d="M4 2.5v11h8"/><path d="M7 5.5h5M7 8.5h5"/>',
    select: '<path d="M4 2.5v10.5l2.8-2.6 1.9 4 1.7-.8-1.9-3.9 3.9-.2z" fill="currentColor" stroke="none"/>',
    node: '<path d="M4 2.5v10.5l2.8-2.6 1.9 4 1.7-.8-1.9-3.9 3.9-.2z"/>',
    text: '<path d="M3 3.5h10M8 3.5v9.5M6.2 13h3.6"/>',
    frame: '<rect x="2.5" y="2.5" width="11" height="11" rx="1"/><path d="M5.5 5.8h5M8 5.8v5"/>',
    rect: '<rect x="2.5" y="3.5" width="11" height="9" rx=".5"/>',
    ellipse: '<ellipse cx="8" cy="8" rx="5.5" ry="4.5"/>',
    line: '<path d="M3 13L13 3"/>',
    pen: '<path d="M8 2.2l3.8 6.3L8 13.8 4.2 8.5z"/><path d="M8 2.2v5.3"/><circle cx="8" cy="8.6" r=".9"/>',
    image: '<rect x="2.5" y="3.5" width="11" height="9" rx=".5"/><path d="M2.5 10.8l3.3-3 2.9 2.4 1.9-1.4 2.9 2.3"/><circle cx="10.6" cy="6.3" r=".9"/>',
    table: '<rect x="2.5" y="3" width="11" height="10" rx=".5"/><path d="M2.5 6.3h11M2.5 9.6h11M6.2 3v10M9.8 3v10"/>',
    hand: '<path d="M5.2 8.6V4.4a1 1 0 0 1 2 0v3.4M7.2 7.6V3.3a1 1 0 0 1 2 0v4.3M9.2 7.8V4.2a1 1 0 0 1 2 0v4.4M11.2 8.6V6.6a1 1 0 0 1 2 0v3.2c0 2.6-2 4.4-4.6 4.4-1.9 0-3-.8-4-2.3L3 9.6a1 1 0 0 1 1.6-1.1l.6.9"/>',
    zoom: '<circle cx="7" cy="7" r="4.3"/><path d="M10.2 10.2L13.8 13.8"/>',
    alStart: '<path d="M2.5 3.5h11M2.5 6.5h7M2.5 9.5h11M2.5 12.5h6"/>',
    alCenter: '<path d="M2.5 3.5h11M4.5 6.5h7M2.5 9.5h11M5 12.5h6"/>',
    alEnd: '<path d="M2.5 3.5h11M6.5 6.5h7M2.5 9.5h11M7.5 12.5h6"/>',
    alJustify: '<path d="M2.5 3.5h11M2.5 6.5h11M2.5 9.5h11M2.5 12.5h6"/>',
    alCJustify: '<path d="M2.5 3.5h11M2.5 6.5h11M2.5 9.5h11M5 12.5h6"/>',
    alEJustify: '<path d="M2.5 3.5h11M2.5 6.5h11M2.5 9.5h11M7.5 12.5h6"/>',
    alOutside: '<path d="M8 2v12M1.5 4h4M1.5 8h2.5M1.5 12h4M10.5 4h4M12 8h2.5M10.5 12h4"/>',
    alInside: '<path d="M8 2v12M1.5 4h4M3 8h2.5M1.5 12h4M10.5 4h4M10.5 8H13M10.5 12h4"/>',
    alLeft: '<path d="M2.5 2v12M5 4h8.5M5 8h5M5 12h7"/>',
    alRight: '<path d="M13.5 2v12M2.5 4H11M6 8h5M4 12h7"/>',
    alFull: '<path d="M2.5 3.5h11M2.5 6.5h11M2.5 9.5h11M2.5 12.5h11"/>',
    bullets:
        '<circle cx="3.4" cy="4" r=".9" fill="currentColor"/><circle cx="3.4" cy="8" r=".9" fill="currentColor"/><circle cx="3.4" cy="12" r=".9" fill="currentColor"/><path d="M6.5 4h7M6.5 8h7M6.5 12h7"/>',
    numbered:
        '<path d="M2.6 2.9l1-.6v3.4M2.5 7.3c.3-.6 1.9-.6 1.9.3 0 .8-1.9 1.4-1.9 2.2h2M2.6 11.2h1.7l-.9 1.1c.9 0 1.2.4 1.2.8 0 .9-1.5 1-2 .4M6.5 4h7M6.5 8h7M6.5 12h7"/>',
    indent: '<path d="M2.5 3.5h11M7 6.5h6.5M7 9.5h6.5M2.5 12.5h11M2.6 6.3l2.2 1.7-2.2 1.7"/>',
    outdent: '<path d="M2.5 3.5h11M7 6.5h6.5M7 9.5h6.5M2.5 12.5h11M4.8 6.3L2.6 8l2.2 1.7"/>',
    link: '<path d="M7 9.1a2.4 2.4 0 0 0 3.4 0l2-2a2.4 2.4 0 0 0-3.4-3.4l-.8.8"/><path d="M9 6.9a2.4 2.4 0 0 0-3.4 0l-2 2a2.4 2.4 0 0 0 3.4 3.4l.8-.8"/>',
    footnote: '<path d="M2.5 5.5h7M2.5 8.5h7M2.5 11.5h5M11.5 3.4l1.2-.9v4"/>',
    reference: '<path d="M2.5 8h7.5M7.6 5.5L10.1 8l-2.5 2.5M12.8 3.5v9"/>',
    front: '<rect x="2.5" y="2.5" width="7" height="7" rx=".5"/><rect x="6.5" y="6.5" width="7" height="7" rx=".5" fill="currentColor"/>',
    forward:
        '<rect x="2.5" y="2.5" width="7" height="7" rx=".5" stroke-dasharray="1.5 1.3"/><rect x="6.5" y="6.5" width="7" height="7" rx=".5" fill="currentColor" fill-opacity=".45"/>',
    backward:
        '<rect x="6.5" y="6.5" width="7" height="7" rx=".5" stroke-dasharray="1.5 1.3"/><rect x="2.5" y="2.5" width="7" height="7" rx=".5" fill="currentColor" fill-opacity=".45"/>',
    back: '<rect x="6.5" y="6.5" width="7" height="7" rx=".5"/><rect x="2.5" y="2.5" width="7" height="7" rx=".5" fill="currentColor"/>',
    vaTop: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><path d="M5 5.2h6M5 7.4h6"/>',
    vaCenter: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><path d="M5 6.9h6M5 9.1h6"/>',
    vaBottom: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><path d="M5 8.6h6M5 10.8h6"/>',
    vaJustify:
        '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><path d="M5 5.2h6M5 8h6M5 10.8h6"/>',
    contain:
        '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><rect x="4.5" y="5.5" width="7" height="5" fill="currentColor" fill-opacity=".35"/>',
    cover: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><rect x="1" y="4" width="14" height="8" fill="currentColor" fill-opacity=".35" stroke="none"/>',
    stretch:
        '<rect x="2.5" y="2.5" width="11" height="11" rx=".5" fill="currentColor" fill-opacity=".35"/><path d="M5 8h6M5 8l1.3-1.3M5 8l1.3 1.3M11 8l-1.3-1.3M11 8l-1.3 1.3"/>',
    magnet: '<path d="M4 2.5v5.3a4 4 0 0 0 8 0V2.5H9.6v5.3a1.6 1.6 0 0 1-3.2 0V2.5z"/><path d="M4 5h2.4M9.6 5H12"/>',
    chain: '<path d="M6 6.5V5a2 2 0 0 1 4 0v1.5M6 9.5V11a2 2 0 0 0 4 0V9.5M8 6.5v3"/>',
    'rotate-left': '<path d="M3.4 8.4A4.6 4.6 0 1 0 8 3.4H5.4M7 1.8 5.4 3.4 7 5"/>',
    'flip-x':
        '<path d="M8 1.5v13" stroke-dasharray="1.5 2"/><path d="M5.5 3 1 13h4.5z"/><path d="M10.5 3 15 13h-4.5z" fill="currentColor"/>',
    'flip-y':
        '<path d="M1.5 8h13" stroke-dasharray="1.5 2"/><path d="M3 5.5 13 1v4.5z"/><path d="M3 10.5 13 15v-4.5z" fill="currentColor"/>',
    rotate: '<path d="M12.6 8.4A4.6 4.6 0 1 1 8 3.4h2.6"/><path d="M9 1.8l1.6 1.6L9 5"/>',
    eye: '<path d="M1.5 8s2.5-4.4 6.5-4.4S14.5 8 14.5 8s-2.5 4.4-6.5 4.4S1.5 8 1.5 8z"/><circle cx="8" cy="8" r="1.9"/>',
    lock: '<rect x="4" y="7.2" width="8" height="6.3" rx=".8"/><path d="M5.8 7.2V5.4a2.2 2.2 0 0 1 4.4 0v1.8"/>',
    chevDown: '<path d="M4.5 6.2L8 9.7l3.5-3.5"/>',
    chevRight: '<path d="M6.2 4.5L9.7 8l-3.5 3.5"/>',
    chevLeft: '<path d="M9.8 4.5L6.3 8l3.5 3.5"/>',
    plus: '<path d="M8 3v10M3 8h10"/>',
    minus: '<path d="M3 8h10"/>',
    trash: '<path d="M3 4.5h10M6.2 4.5V3h3.6v1.5M4.4 4.5l.7 9h5.8l.7-9"/>',
    page: '<path d="M4 2.5h5.5l2.5 2.5v8.5H4z"/><path d="M9.5 2.5V5H12"/>',
    pages: '<path d="M5.5 4.5V2.5h5l2.5 2.5v7H11"/><path d="M3 5h5.5L11 7.5V14H3z"/>',
    group: '<rect x="2" y="2" width="12" height="12" rx="1" stroke-dasharray="2 1.6"/><rect x="4.5" y="4.5" width="4" height="4"/><rect x="7.5" y="7.5" width="4" height="4"/>',
    ungroup:
        '<rect x="2.5" y="2.5" width="5" height="5"/><rect x="8.5" y="8.5" width="5" height="5"/>',
    isolate: '<circle cx="8" cy="8" r="5.5"/><circle cx="8" cy="8" r="2"/>',
    undo: '<path d="M5.6 4.4L3 7l2.6 2.6"/><path d="M3 7h6.5a3.5 3.5 0 0 1 0 7H8"/>',
    redo: '<path d="M10.4 4.4L13 7l-2.6 2.6"/><path d="M13 7H6.5a3.5 3.5 0 0 0 0 7H8"/>',
    search: '<circle cx="7" cy="7" r="4.3"/><path d="M10.2 10.2L13.5 13.5"/>',
    source: '<path d="M5.6 4.5L2 8l3.6 3.5M10.4 4.5L14 8l-3.6 3.5"/>',
    warn: '<path d="M8 2.5l6 10.5H2z"/><path d="M8 6.5v3M8 11.3v.2"/>',
    check: '<path d="M3 8.5l3.2 3L13 4.5"/>',
    columns:
        '<rect x="2.5" y="3" width="4.6" height="10" rx=".4"/><rect x="8.9" y="3" width="4.6" height="10" rx=".4"/>',
    gutter: '<path d="M2.5 3v10M13.5 3v10M5.5 8h5M5.5 8l1.3-1.3M5.5 8l1.3 1.3M10.5 8l-1.3-1.3M10.5 8l-1.3 1.3"/>',
    inset: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><rect x="5" y="5" width="6" height="6" stroke-dasharray="1.4 1.2"/>',
    wrapNone:
        '<path d="M2.5 3.5h11M2.5 6h11M2.5 8.5h11M2.5 11h11"/><rect x="5.5" y="5" width="5" height="4.5" fill="currentColor" fill-opacity=".35" stroke="none"/>',
    wrapBounds:
        '<path d="M2.5 3.5h11M2.5 6h2M11.5 6h2M2.5 8.5h2M11.5 8.5h2M2.5 11h11"/><rect x="5.5" y="5" width="5" height="4.5" fill="currentColor" fill-opacity=".35" stroke="none"/>',
    wrapOutline:
        '<path d="M2.5 3.5h11M2.5 6h2.5M11 6h2.5M2.5 8.5h3.2M10.3 8.5h3.2M2.5 11h11"/><circle cx="8" cy="7.3" r="2.5" fill="currentColor" fill-opacity=".35" stroke="none"/>',
    wrapJump:
        '<path d="M2.5 3.5h11M2.5 11h11M2.5 13.5h11"/><rect x="5.5" y="5" width="5" height="4.5" fill="currentColor" fill-opacity=".35" stroke="none"/>',
    wrapJumpCol:
        '<path d="M2.5 3.5h11"/><rect x="5.5" y="5" width="5" height="4.5" fill="currentColor" fill-opacity=".35" stroke="none"/><path d="M2.5 13h11" stroke-dasharray="1.4 1.2"/>',
    rowAbove:
        '<rect x="2.5" y="7" width="11" height="6.5" rx=".5"/><path d="M2.5 10.2h11M8 1.8v4M6 3.8h4"/>',
    rowBelow:
        '<rect x="2.5" y="2.5" width="11" height="6.5" rx=".5"/><path d="M2.5 5.7h11M8 10.2v4M6 12.2h4"/>',
    colLeft:
        '<rect x="7" y="2.5" width="6.5" height="11" rx=".5"/><path d="M10.2 2.5v11M1.8 8h4M3.8 6v4"/>',
    colRight:
        '<rect x="2.5" y="2.5" width="6.5" height="11" rx=".5"/><path d="M5.7 2.5v11M10.2 8h4M12.2 6v4"/>',
    delRow: '<rect x="2.5" y="2.5" width="11" height="11" rx=".5"/><path d="M2.5 6.2h11M2.5 9.8h11"/><path d="M5.5 7.1l5 1.8" stroke-width="1.8"/>',
    merge: '<rect x="2.5" y="3" width="11" height="10" rx=".5"/><path d="M4.8 8h6.4M4.8 8l1.4-1.4M4.8 8l1.4 1.4M11.2 8l-1.4-1.4M11.2 8l-1.4 1.4"/>',
    header: '<rect x="2.5" y="3" width="11" height="10" rx=".5"/><rect x="2.5" y="3" width="11" height="3.2" fill="currentColor" fill-opacity=".45"/><path d="M2.5 9.6h11M8 3v10"/>',
    history: '<circle cx="8" cy="8" r="5.5"/><path d="M8 5v3.2l2.1 1.3"/>',
    shield: '<path d="M8 2.2l5 1.8v3.7c0 3-2.2 5.2-5 6.1-2.8-.9-5-3.1-5-6.1V4z"/><path d="M5.8 8.1l1.6 1.5 3-3.1"/>',
    replace:
        '<path d="M3 6.5A5 5 0 0 1 12.2 5M13 9.5A5 5 0 0 1 3.8 11"/><path d="M12.6 2.6V5.3H9.9M3.4 13.4v-2.7h2.7"/>',
    dash: '<path d="M2 8h3M7 8h3M12 8h2"/>',
    corner: '<path d="M3 13V8a5 5 0 0 1 5-5h5"/>',
    opacity:
        '<circle cx="8" cy="8" r="5.5"/><path d="M8 2.5a5.5 5.5 0 0 1 0 11z" fill="currentColor"/>',
    size: '<path d="M2 12.5L5.2 4h.6l3.2 8.5M3.2 9.6h4.6"/><path d="M11.5 3.5v5M9.5 5.5l2-2 2 2"/>',
    shrink: '<path d="M2 12.5L5.2 4h.6l3.2 8.5M3.2 9.6h4.6"/><path d="M11.5 3.5v5M9.5 6.5l2 2 2-2"/>',
    leading:
        '<path d="M6 3.5h7.5M6 8h7.5M6 12.5h7.5M3 3.2v9.6M1.7 4.5L3 3.2l1.3 1.3M1.7 11.5L3 12.8l1.3-1.3"/>',
    tracking:
        '<path d="M3 3.5l2.2 6.5 2.2-6.5M8.6 10V5.5M8.6 7.5a1.8 1.8 0 0 1 3.6 0V10M2 13h12M2 13l1.3-1.2M2 13l1.3 1.2M14 13l-1.3-1.2M14 13l-1.3 1.2"/>',
    spaceBefore: '<path d="M2.5 9.5h11M2.5 12.5h11M8 2v5M6.2 5.2L8 7l1.8-1.8"/>',
    spaceAfter: '<path d="M2.5 3.5h11M2.5 6.5h11M8 14V9M6.2 10.8L8 9l1.8 1.8"/>',
    indStart: '<path d="M6 3.5h7.5M6 6.5h7.5M6 9.5h7.5M6 12.5h7.5M2 6l2 2-2 2"/>',
    indEnd: '<path d="M2.5 3.5H10M2.5 6.5H10M2.5 9.5H10M2.5 12.5H10M14 6l-2 2 2 2"/>',
    indFirst: '<path d="M6.5 3.5h7M2.5 6.5h11M2.5 9.5h11M2.5 12.5h11M2.5 2l2 1.5-2 1.5"/>',
    baselineShift:
        '<path d="M2 12.5h12"/><path d="M4 11L6 4l2 7M4.7 8.6h2.6"/><path d="M11.5 10V4M9.8 5.7l1.7-1.7 1.7 1.7"/>',
    hscale: '<path d="M4.5 12V4h7M4.5 8h5"/><path d="M2 14h12M2 14l1.2-1.2M14 14l-1.2-1.2"/>',
    vscale: '<path d="M5.5 12.5V3.5h5M5.5 8h4"/><path d="M13.5 2v12M12.3 3.2L13.5 2l1.2 1.2M12.3 12.8l1.2 1.2 1.2-1.2"/>',
    slant: '<path d="M6.5 12.5L9 3.5h4M7.8 8h3.7"/><path d="M2 13.5h12" stroke-dasharray="1.2 1.2"/>',
    dropcap:
        '<rect x="2.5" y="3" width="5" height="5.5" fill="currentColor" fill-opacity=".35"/><path d="M9.5 3.5h4M9.5 6h4M9.5 8.5h4M2.5 11h11M2.5 13.5h11"/>',
    thread: '<rect x="2" y="3" width="5" height="10" rx=".5"/><rect x="9" y="3" width="5" height="10" rx=".5"/><path d="M7 5.5h2M8.2 4.7L9 5.5l-.8.8"/>',
    more: '<circle cx="4" cy="8" r=".9" fill="currentColor"/><circle cx="8" cy="8" r=".9" fill="currentColor"/><circle cx="12" cy="8" r=".9" fill="currentColor"/>',
    panelMenu: '<path d="M3 4.5h10M3 8h10M3 11.5h10"/>',
    close: '<path d="M4.5 4.5l7 7M11.5 4.5l-7 7"/>',
    fit: '<path d="M2.5 5.5v-3h3M10.5 2.5h3v3M13.5 10.5v3h-3M5.5 13.5h-3v-3"/>',
    outlineTree: '<path d="M2.5 3.5h8M4.5 7h8M4.5 10.5h6M2.5 14h8"/>',
    layers: '<path d="M8 2.5l5.5 3-5.5 3-5.5-3z"/><path d="M2.5 8.5l5.5 3 5.5-3"/><path d="M2.5 11.3l5.5 3 5.5-3"/>',
    caps: '<path d="M1.8 12L4.6 4h.6l2.8 8M2.8 9.4h4.2M9.2 12l2.2-6h.4l2.2 6M10 10h3.4"/>',
    quote: '<path d="M3 11.5c0-3 1-5 3-6M9 11.5c0-3 1-5 3-6"/><path d="M3 11.5h2.5V9H3zM9 11.5h2.5V9H9z" fill="currentColor"/>',
    code: '<path d="M5.6 4.5L2 8l3.6 3.5M10.4 4.5L14 8l-3.6 3.5M9 3.5L7 12.5"/>',
    paint: '<path d="M3 3.5h8v3.5H3zM11 5.2h2v3.5H8v2.3"/><path d="M7 11h2v3.5H7z"/>',
    clear: '<path d="M3.5 3.5h7M7 3.5l-2 9M9.6 9.6l3.8 3.8M13.4 9.6l-3.8 3.8"/>',
    insert: '<rect x="2.5" y="2.5" width="11" height="11" rx="1"/><path d="M8 5v6M5 8h6"/>',
    find: '<circle cx="7" cy="7" r="4.3"/><path d="M10.2 10.2L13.5 13.5"/>',
    person: '<circle cx="8" cy="5.5" r="2.5"/><path d="M3 13.5c.5-2.7 2.6-4 5-4s4.5 1.3 5 4"/>',
    spine: '<path d="M8 2v12" stroke-dasharray="1.4 1.2"/><path d="M2.5 4h4M2.5 7h4M2.5 10h4M9.5 4h4M9.5 7h4M9.5 10h4"/>',
};
