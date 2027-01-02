'use strict';
// A sections publication already indexes every page, including empty sheets.
// The standalone document has no section index.
const pageRects = () => {
    const pages = litrynCurrentPaint?.pages ?? document.querySelectorAll('svg.page');
    return {
        count: pages.length,
        at: (i) => (pages[i].svg ?? pages[i]).getBoundingClientRect(),
    };
};

// Pages stand in order down the document. Intersect their open edges with
// [top, bottom), including partially visible pages, at the current zoom.
const visible = (pages, top, bottom) => {
    const first = (beyond) => {
        let low = 0,
            high = pages.count;
        while (low < high) {
            const middle = low + Math.floor((high - low) / 2);
            if (beyond(pages.at(middle))) high = middle;
            else low = middle + 1;
        }
        return low;
    };
    const end = first((rect) => rect.top >= bottom);
    return [
        Math.min(
            first((rect) => rect.bottom > top),
            end,
        ),
        end,
    ];
};

// A distant reveal scrolls the least that brings its stop into view. The stop
// on a pending page does not exist yet. From above, at most one viewport of
// preceding sheets can come with it, from below the following sheets. Demand
// those sheets with the destination, never the gap back to the current view.
// This only requests paint. The worker must still prove the stop after adoption.
window.litrynRevealWindow = (page) => {
    const pages = pageRects(),
        height = window.innerHeight;
    if (!Number.isSafeInteger(page) || page < 0 || page >= pages.count || height <= 0) return null;
    const rect = pages.at(page);
    if (rect.top >= height) return [visible(pages, rect.top - height, rect.top)[0], page + 1];
    if (rect.bottom <= 0) return [page, visible(pages, rect.bottom, rect.bottom + height)[1]];
    return [page, page + 1];
};

// Where the page looks (EDITOR_APP "Protocol"): the viewport's first page and its last plus
// one, [0, 0] before a page is shown. The editor states them with each request, so the worker
// composes those pages exactly. Measured once a frame after a scroll, a resize, a change of
// scale or an installation, never while a request is made; the pages it came near then show their
// glyphs and what is selected and found on them. What is drawn over the pages in view hears of
// others there as `litryn-viewed`.
let litrynViewportValue = [0, 0],
    litrynViewportMeasuring = 0;
const litrynViewportMeasure = () => {
    litrynViewportMeasuring = 0;
    const pages = pageRects(),
        height = window.innerHeight,
        was = litrynViewportValue;
    litrynViewportValue = visible(pages, 0, height);
    const near = visible(pages, -height, 2 * height);
    window.litrynGlyphView(
        near,
        (litrynCurrentPaint?.pages ?? []).slice(...near).flatMap((page) => page.layers ?? []),
    );
    if (litrynViewportValue.some((page, i) => page !== was[i]))
        window.dispatchEvent(new Event('litryn-viewed'));
};
// Whether the view, still a frame after it was measured, holds a page left pending (PUBLISHING
// "Pending pages"): the person sees that page and may press it, so the editor asks for it at once
// rather than once the session has been quiet a while. Told after each installation and each
// still view; a view still moving is told once it stops.
let litrynViewportSettling = 0;
const litrynViewportSettled = () => {
    litrynViewportSettling = 0;
    if (litrynViewportMeasuring) return;
    const host =
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    host?.viewed?.(window, !!window.litrynPreview?.pendingAmong?.(...litrynViewportValue));
};
const litrynViewportChanged = () => {
    if (!litrynViewportMeasuring)
        litrynViewportMeasuring = requestAnimationFrame(() => {
            litrynViewportMeasure();
            cancelAnimationFrame(litrynViewportSettling);
            litrynViewportSettling = requestAnimationFrame(litrynViewportSettled);
            window.litrynPreview?.drawNear();
        });
};
window.addEventListener('scroll', litrynViewportChanged, { capture: true, passive: true });
window.addEventListener('resize', litrynViewportChanged);
window.addEventListener('litryn-view', litrynViewportChanged);
window.addEventListener('load', litrynViewportChanged);
window.litrynViewport = () => litrynViewportValue;
