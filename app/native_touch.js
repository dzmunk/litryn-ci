'use strict';
// A finger on the page (EDITOR_APP "Touch selection"), as Android's own text fields and Word for
// Android take it: a tap places the caret where the finger lifts; a finger held still selects the
// word under it, with a handle at each end that a finger drags a character at a time (inside a
// word too), the page scrolling while a handle is held at the window's edge; a moving finger
// scrolls and pinches as the browser does. The selection is the page's own (its native stops,
// painted by the page), never the browser's; its menu offers Cut and Copy, the phone's keyboard
// its paste. Events and handles only: the page supplies every press, extension and edit.
window.litrynTouchSelection = ({
    document,
    signal,
    usable,
    press,
    extend,
    selection,
    ends,
    clipboard,
}) => {
    const HOLD = 500,
        SLOP = 10,
        EDGE = 32,
        STEP = 12;
    const window = document.defaultView;
    const listen = (target, type, callback, options = {}) =>
        target.addEventListener(type, callback, { ...options, signal });
    // The finger down on the page: where, and whether it has been held into a selection.
    let finger = null,
        // The handle a finger drags: its element, the other end it keeps, and the finger's
        // distance below the end it holds.
        drag = null,
        scrolling = 0,
        placing = 0,
        shown = false;
    // One set per page: a build of the page replaces the last one's.
    const fresh = (tag, id) => {
        document.getElementById(id)?.remove();
        const element = document.createElement(tag);
        element.id = id;
        return element;
    };
    const make = (end) => {
        const handle = fresh('div', `litryn-handle-${end}`);
        handle.className = 'litryn-handle';
        handle.hidden = true;
        handle.setAttribute('aria-hidden', 'true');
        document.documentElement.append(handle);
        return handle;
    };
    const handles = [make('anchor'), make('focus')];
    const menu = fresh('div', 'litryn-selection-menu');
    menu.setAttribute('role', 'menu');
    menu.setAttribute('aria-label', 'Selection');
    menu.hidden = true;
    for (const [label, cut] of [
        ['Cut', true],
        ['Copy', false],
    ]) {
        const item = document.createElement('button');
        item.type = 'button';
        item.setAttribute('role', 'menuitem');
        item.textContent = label;
        item.dataset.action = label.toLowerCase();
        // The field keeps focus and the keyboard: the button takes none.
        listen(item, 'pointerdown', (event) => event.preventDefault());
        listen(item, 'click', () => {
            hideMenu();
            clipboard(cut);
        });
        menu.append(item);
    }
    document.documentElement.append(menu);
    signal.addEventListener('abort', () => {
        clearTimeout(finger?.timer);
        cancelAnimationFrame(scrolling);
        cancelAnimationFrame(placing);
        for (const element of [...handles, menu]) element.remove();
    });
    const hideMenu = () => {
        if (!menu.hidden) menu.hidden = true;
    };
    const hideAll = () => {
        for (const handle of handles) if (!handle.hidden) handle.hidden = true;
        hideMenu();
    };
    // Where an end stands on the screen: its caret line's box, read in the frame after the
    // selection changed or the page moved, never in the task that wrote the page.
    const box = (element) => element?.getBoundingClientRect() ?? null;
    const place = () => {
        const current = selection();
        if (!shown || !current || current.collapsed) {
            cancelAnimationFrame(placing);
            placing = 0;
            hideAll();
        } else if (!placing) placing = requestAnimationFrame(placeNow);
    };
    const placeNow = () => {
        placing = 0;
        const current = selection();
        const { anchor, focus } = ends();
        const a = box(anchor),
            f = box(focus);
        if (!shown || !current || current.collapsed || !a || !f) return hideAll();
        // The dragged handle stands at the end it moves, the other at the end it keeps.
        const moving = drag?.handle ?? handles[1],
            kept = moving === handles[0] ? handles[1] : handles[0];
        for (const [handle, at] of [
            [kept, a],
            [moving, f],
        ]) {
            handle.hidden = false;
            handle.style.left = `${window.scrollX + (at.left + at.right) / 2}px`;
            handle.style.top = `${window.scrollY + at.bottom}px`;
        }
        if (!drag && !finger) {
            const top = Math.min(a.top, f.top),
                left = Math.min(a.left, f.left);
            menu.hidden = false;
            menu.style.left = `${window.scrollX + Math.max(4, left)}px`;
            menu.style.top = `${window.scrollY + Math.max(4, top - menu.offsetHeight - 8)}px`;
        } else hideMenu();
    };
    const hide = () => {
        shown = false;
        place();
    };
    const release = () => {
        clearTimeout(finger?.timer);
        finger = null;
    };
    // Held still: the word under the finger, its handles and its menu.
    const hold = () => {
        if (!finger || !usable()) return release();
        finger.held = true;
        press(finger.x, finger.y, 2);
        shown = !!selection() && !selection().collapsed;
        place();
    };
    listen(document, 'pointermove', (event) => {
        if (finger?.id !== event.pointerId || finger.held) return;
        // A moving finger scrolls or pinches: no tap and no hold.
        if (Math.hypot(event.clientX - finger.x, event.clientY - finger.y) > SLOP) release();
    });
    listen(document, 'pointercancel', (event) => {
        if (finger?.id !== event.pointerId) return;
        const held = finger.held;
        release();
        if (held) place();
    });
    listen(document, 'pointerup', (event) => {
        if (finger?.id !== event.pointerId) return;
        const { held, x, y } = finger;
        release();
        if (held) place();
        // A tap: the caret where the finger lifts, the selection and its handles gone.
        else if (usable()) {
            hide();
            press(x, y, 1);
        }
    });
    // A handle dragged: its end follows the finger a stop at a time; held at the window's top or
    // bottom edge, the page scrolls and the end follows on.
    const follow = () => {
        if (!drag) return;
        extend(drag.kept, drag.x, drag.y - drag.below);
        place();
    };
    const scroll = () => {
        cancelAnimationFrame(scrolling);
        scrolling = 0;
        if (!drag) return;
        const step = drag.y < EDGE ? -STEP : drag.y > window.innerHeight - EDGE ? STEP : 0;
        if (!step) return;
        window.scrollBy(0, step);
        follow();
        scrolling = requestAnimationFrame(scroll);
    };
    for (const handle of handles) {
        listen(handle, 'pointerdown', (event) => {
            const current = selection();
            if (!current || current.collapsed || !usable()) return;
            event.preventDefault();
            event.stopPropagation();
            handle.setPointerCapture?.(event.pointerId);
            // At rest the second handle stands at the focus, the first at the anchor: the other
            // handle's end stays, this one's moves.
            const { anchor, focus } = ends();
            const end = box(handle === handles[1] ? focus : anchor);
            drag = {
                handle,
                id: event.pointerId,
                kept: handle === handles[1] ? current.anchor : current.focus,
                x: event.clientX,
                y: event.clientY,
                below: Math.max(0, event.clientY - ((end?.top ?? 0) + (end?.bottom ?? 0)) / 2),
            };
            hideMenu();
        });
        listen(handle, 'pointermove', (event) => {
            if (drag?.id !== event.pointerId) return;
            drag.x = event.clientX;
            drag.y = event.clientY;
            follow();
            if (!scrolling) scroll();
        });
        for (const type of ['pointerup', 'pointercancel'])
            listen(handle, type, (event) => {
                if (drag?.id !== event.pointerId) return;
                drag = null;
                cancelAnimationFrame(scrolling);
                scrolling = 0;
                place();
            });
    }
    return Object.freeze({
        // A finger down on the page: a tap or a hold, decided by what it does next.
        down: (event) => {
            release();
            hideMenu();
            finger = {
                id: event.pointerId,
                x: event.clientX,
                y: event.clientY,
                held: false,
                timer: setTimeout(hold, HOLD),
            };
        },
        // Whether a finger is down or has just selected: the browser's own menu stays shut.
        touching: () => !!finger || !!drag,
        // The selection changed or the page moved: the handles follow it, or go with it.
        update: place,
        hide,
    });
};
