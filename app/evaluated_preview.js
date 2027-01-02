'use strict';
const litrynPreviewLifetime = { retired: false, geometry: null, listeners: new AbortController() };
window.litrynPreviewLifecycle = Object.freeze({
    retire: () => {
        litrynPreviewLifetime.retired = true;
        litrynPreviewLifetime.listeners.abort();
        litrynPreviewLifetime.geometry?.release();
        litrynPreviewLifetime.geometry = null;
        litrynPreviewLifetime.adoptRoot = null;
        window.litrynPreview?.retire(window.litrynPreview.publication);
    },
});
addEventListener('pagehide', () => window.litrynPreviewLifecycle.retire(), { once: true });
// A press on a pending page (PUBLISHING "Update transport"), in that page's own
// coordinates: it waits for a publication in which the page is exact, which takes it as it is
// adopted, unless another press or Escape comes first; a key pressed meanwhile follows it.
let litrynHeldPress = null;
// Who placed the view last (EDITOR_APP "The caret"). What the person types, a caret key or a
// command's key, and from anywhere a command that changes content at the caret or shows a place
// (commands/registry.ts `shows`), ask for the caret in sight, however late its page lands; their
// wheel, scrollbar or touch scroll after it (from when it moves the view, though heard a frame
// later), or a zoom, ends that until they act again, as a caret they took away stays away
// (`litrynShownCaret`). A press asks for nothing: its caret stands where they look. One order
// counts both, the window's and its successor's.
window.litrynView = (() => {
    let order = 0,
        acted = 0,
        left = 0,
        wheel = 0, // the wheel whose scrolling goes on, which an act may follow
        turned = 0, // when it last turned or scrolled, in milliseconds
        own = null, // where the editor itself last put the view
        // Where the view stood when its last scroll was heard or the editor put it: a scroll is
        // heard only at the next frame, and one made before then has left already.
        heard = [window.scrollX, window.scrollY],
        // A scroll is heard at the next frame, after a key pressed meanwhile: one heard then was
        // made before the act, or by it, never a step away from what it asked.
        asking = false,
        // The editor put the view since the last frame (`placed`): a scroll heard before the next
        // frame's callbacks is its own, and where the view stands is read in that frame, never in
        // the task that wrote the page.
        placing = 0;
    const passive = { capture: true, passive: true };
    const act = () => {
        acted = ++order;
        if (asking) return;
        asking = true;
        requestAnimationFrame(() => {
            asking = false;
        });
    };
    addEventListener('keydown', (event) => litrynCaretKey(event) && act(), passive);
    for (const type of ['beforeinput', 'paste', 'drop']) addEventListener(type, act, passive);
    addEventListener(
        'wheel',
        () => {
            left = wheel = ++order;
            turned = performance.now();
        },
        passive,
    );
    addEventListener(
        'scroll',
        () => {
            heard = [window.scrollX, window.scrollY];
            if (placing) own = heard;
            if (own && heard[0] === own[0] && heard[1] === own[1]) return;
            own = null;
            // A wheel's scrolling runs on after it, past a key pressed meanwhile.
            const now = performance.now();
            if (wheel && now - turned < 500) turned = now;
            else if (!asking) {
                wheel = 0;
                left = ++order;
            }
        },
        passive,
    );
    const placed = () => {
        if (placing) return;
        placing = requestAnimationFrame(() => {
            placing = 0;
            own = heard = [window.scrollX, window.scrollY];
        });
    };
    return Object.freeze({
        act,
        // A zoom, which need not scroll.
        leave: () => {
            left = ++order;
        },
        left: () =>
            left > acted ||
            (!asking && !placing && (window.scrollX !== heard[0] || window.scrollY !== heard[1])),
        placed,
        // The window that takes another's place takes its order, and stands where the editor put
        // it: where the other stood.
        state: () => [order, acted, left],
        follow: (state) => {
            [order, acted, left] = state;
            placed();
        },
    });
})();
// The caret shown, by its stops' places (null: the person took it away), the column it keeps going
// up and down, the unit a double or triple click or a Ctrl+click selected it by (`unit`, its kind
// and the unit first selected), whether the view has yet to show it (`reveal`), whether it came
// with a publication, nothing having placed it since (`brought`), and the document and revision it
// stands in. A later publication of that same revision (pages left pending completed, PUBLISHING
// "Pending pages") takes it where it stands rather than the edit's relocation, its unit and the
// view it waits for with it.
let litrynShownCaret = null;
// A press carried behind what is typed (a caret move the editor gives back in its turn): the place
// in the text under it (litrynTextPlaces), or with no text there the point on its page in that
// page's own coordinates; its keys (`menu`: a right click for the text menu), and how many presses
// in a row it makes.
const litrynPress = (event, count, place = null, drag = false) => {
    const svg =
        event.target?.closest?.('svg.page') ??
        document
            .elementsFromPoint(event.clientX, event.clientY)
            .map((element) => element.closest?.('svg.page'))
            .find(Boolean);
    const page = litrynCurrentPaint?.pages.findIndex((p) => p.svg === svg) ?? -1;
    const matrix = page < 0 ? null : svg.getScreenCTM();
    if (!matrix) return null;
    const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(
        DOMMatrix.fromMatrix(matrix).inverse(),
    );
    if (!Number.isFinite(at.x) || !Number.isFinite(at.y)) return null;
    const { shiftKey, altKey, ctrlKey, metaKey } = event;
    const keys = { shiftKey, altKey, ctrlKey, metaKey, ...(event.menu ? { menu: true } : {}) };
    // Its pointer too, which the editor follows while the press waits (EDITOR_APP "A press that
    // meets pending work").
    const pointer = event.pointerId ?? 0,
        client = [event.clientX, event.clientY],
        down = event.type === 'pointerdown';
    const press = { place, page, x: at.x, y: at.y, count, keys, drag, pointer, client, down };
    return {
        key: 'press',
        shift: shiftKey,
        unit: false,
        press,
        ...(event.menu ? { menu: true } : {}),
    };
};
// Presses in a row: within half a second and 4 pixels of the one before, as a double click
// counts (a pointerdown's own `detail` is 0 in some browsers), in the same `revision` of its
// source: the one before is kept across the publications of that revision this page installs, so
// a double click a completion of pending pages lands between still counts two, and an edit between
// two presses makes the second a press of its own, but for the one a press brought itself.
let litrynLastPress = null;
// The revision a press brought (EDITING "Settings before any text"), and the one it was made in,
// whose text it still is to a press.
let litrynBrought = null;
window.litrynPressBrought = (from, to) => (litrynBrought = { from, to });
// By the address of the page, which says the document alone: one publication after another of it
// leaves the address as it is.
const litrynDocumentId = (address = location) => address.pathname.split('/')[3];
const litrynPressCount = (event, revision) => {
    const last = litrynLastPress;
    const shown = `${litrynDocumentId()}:${revision}`;
    const text = shown === litrynBrought?.to ? litrynBrought.from : shown;
    const near =
        last &&
        last.text === text &&
        event.timeStamp - last.time < 500 &&
        Math.abs(event.clientX - last.x) <= 4 &&
        Math.abs(event.clientY - last.y) <= 4;
    const count = Math.max(event.detail || 0, near ? last.count + 1 : 1);
    litrynLastPress = { text, time: event.timeStamp, x: event.clientX, y: event.clientY, count };
    return count;
};
const litrynHoldPress = (press) => {
    litrynHeldPress = press;
    if (press) document.documentElement.dataset.pressWaiting = '';
    else delete document.documentElement.dataset.pressWaiting;
};
// The frames the editor gives, as the geometry takes them, and their name as a list: read once for
// a list, which every publication of text typed is given again.
const litrynFrameLists = new WeakMap();
const litrynFrameList = (frames) => {
    let read = litrynFrameLists.get(frames);
    if (read) return read;
    const placed = frames.map((frame) => ({
        ...frame,
        left: BigInt(frame.left),
        top: BigInt(frame.top),
        right: BigInt(frame.right),
        bottom: BigInt(frame.bottom),
        matrix: frame.matrix.map((value) => BigInt(value)),
    }));
    litrynFrameLists.set(frames, (read = { key: JSON.stringify(frames), placed }));
    return read;
};
const litrynBuildPreview = async (
    root,
    artifactUrl,
    litrynPreviewLifetime,
    suppliedData = null,
) => {
    const rawEditorHost =
        document.documentElement.dataset.litrynEditor === 'true' && window.parent !== window
            ? window.parent.litrynEditorFrame
            : null;
    // A persistent realm no longer makes Window identity a publication token.
    // Bind every outgoing callback to this exact active publication instead.
    const associated = () => active && window.litrynPreview?.publication === pageToken;
    const editorHost = rawEditorHost
        ? Object.freeze({
              pointer: (win) => {
                  if (associated()) rawEditorHost.pointer?.(win);
              },
              report: (win, text) => {
                  if (associated()) rawEditorHost.report?.(win, text);
              },
              // False when the editor leaves the keyboard in a field the person went to.
              selection: (win, person) =>
                  associated() ? rawEditorHost.selection(win, person) : undefined,
              // The caret was taken away.
              dropped: (win) => {
                  if (associated()) rawEditorHost.dropped?.(win);
              },
              // Whether a press goes to the editor though nothing typed waits.
              carries: (win) => associated() && !!rawEditorHost.carries?.(win),
              history: (win, redo) => {
                  if (associated()) rawEditorHost.history(win, redo);
              },
              clipboard: (win, cut) =>
                  associated() ? rawEditorHost.clipboard(win, cut) : Promise.resolve(),
              keydown: (win, event) => (associated() ? rawEditorHost.keydown(win, event) : false),
              typed: (win, kind) => {
                  if (associated()) rawEditorHost.typed?.(win, kind);
              },
              defer: (...deletion) => {
                  if (associated()) rawEditorHost.defer(...deletion);
              },
              ready: (win) => {
                  if (associated()) rawEditorHost.ready(win);
              },
              problem: (win, invocation, x, y) => {
                  if (associated()) rawEditorHost.problem?.(win, invocation, x, y);
              },
              // Whether the editor's continuation holds input typed meanwhile.
              continuing: (win) => associated() && !!rawEditorHost.continuing?.(win),
              // Whether the page's text stays as it is while the editor answers other work.
              settling: (win) => associated() && !!rawEditorHost.settling?.(win),
              // Input typed while an edit lands, for the continuation: text, a paste, an
              // action (Enter 1, Backspace 2, Delete 3) or a cancel.
              pending: (win, kind, value) => {
                  if (associated()) rawEditorHost.pending?.(win, kind, value);
              },
              // A caret key ('move', its page in it) or a deletion ('action', or 'word' by word,
              // and the page it reaches) that reaches a page still pending, made once that page
              // is exact.
              complete: (win, kind, value, ask) => {
                  if (associated()) rawEditorHost.complete?.(win, kind, value, ask);
              },
              submit: (...edit) =>
                  associated()
                      ? rawEditorHost.submit(...edit)
                      : Promise.resolve({ committed: false }),
              // A page's size and margins, inches, as the editor read them; null before then.
              margins: (win, page) => (associated() ? rawEditorHost.margins?.(win, page) : null),
              // Text typed on a page whose header or footer shows none or nothing.
              marginTyped: (win, page, field, text) => {
                  if (associated()) rawEditorHost.marginTyped?.(win, page, field, text);
              },
          })
        : null;
    performance.mark('litryn-preview-start');
    // What staging and editing its pages read of the publication's snapshot (litrynSnapshot). The
    // rest is read when somebody looks at it (inspectionData).
    const raw = suppliedData || JSON.parse(root.querySelector('#snapshot').textContent);
    const data = window.litrynSnapshot(raw);
    // The page of one text alone, which takes no part in its publication's frames.
    const alone = data.native.selected === true;
    const integer = (x) => Number.isSafeInteger(x) && x >= 0;
    const unhex = (s) => {
        if (typeof s !== 'string' || s.length % 2) throw Error('Invalid byte data');
        // Packet-sized transport: decode directly into its final byte buffer.
        // match(/../g) creates one temporary string per byte on every frame.
        const out = new Uint8Array(s.length / 2);
        const digit = (c) => (c >= 48 && c <= 57 ? c - 48 : c >= 97 && c <= 102 ? c - 87 : -1);
        for (let i = 0; i < out.length; ++i) {
            const high = digit(s.charCodeAt(i * 2)),
                low = digit(s.charCodeAt(i * 2 + 1));
            if (high < 0 || low < 0) throw Error('Invalid byte data');
            out[i] = high * 16 + low;
        }
        return out;
    };
    const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
    const decode = (s) => decoder.decode(unhex(s));
    let pane = root.querySelector('#document');
    const nav = root.querySelector('#components'),
        inspector = root.querySelector('#inspector'),
        excerpt = root.querySelector('#source');
    const paneListeners = [];
    const listenPane = (type, listener) => {
        const options = { signal: litrynPreviewLifetime.listeners.signal };
        paneListeners.push([type, listener, options]);
        pane.addEventListener(type, listener, options);
    };
    litrynPreviewLifetime.adoptRoot = (nextRoot, nextPane) => {
        for (const [type, listener, options] of paneListeners)
            pane.removeEventListener(type, listener, options);
        root = nextRoot;
        pane = nextPane;
        for (const args of paneListeners) pane.addEventListener(...args);
    };
    performance.mark('litryn-preview-snapshot');
    litrynPreviewLifetime.generation = new URL(artifactUrl).pathname.split('/')[4];
    const geometry = await window.litrynNativeGeometry(data, pane, unhex, litrynPreviewLifetime);
    litrynPreviewLifetime.geometry = geometry;
    if (litrynPreviewLifetime.retired) {
        geometry?.release();
        return;
    }
    const pageToken =
        data.publication +
        ':' +
        Array.from(crypto.getRandomValues(new Uint32Array(4)), (x) => x.toString(16)).join('-');
    const buttons = [];
    let selected = null,
        inspections = 0,
        active = true,
        editController = null;
    // The publication's source and its stories' text and calls (litrynInspection): a complete file
    // has them, an edit's publication is asked for them at its own address. A host that shows
    // another publication by then has none (204): that one is on its way to this window, and until
    // it takes it this one asks again.
    const told = async () => {
        if (typeof raw.source === 'string') return raw;
        const { signal } = litrynPreviewLifetime.listeners;
        for (let wait = 100; active; wait *= 2) {
            const reply = await fetch(new URL('inspection.json', artifactUrl), { signal });
            if (!reply.ok) throw Error((await reply.text()).slice(0, 512) || 'No answer');
            if (reply.status !== 204) return reply.json();
            await new Promise((resolve) => setTimeout(resolve, wait));
        }
        return null;
    };
    // They are admitted when first asked. What fails then refuses that inspection, never the
    // publication's editing, and the next inspection asks again.
    let held = null,
        asked = null;
    const inspectionData = async () => {
        if (!active) throw Error('This publication has retired');
        return (asked ??= (async () => {
            try {
                const answer = await told();
                if (!active) throw Error('This publication has retired');
                const { source, stories } = window.litrynInspection(data, answer);
                return (held = {
                    source: unhex(source),
                    stories: stories.map((story) => ({ ...story, text: unhex(story.text) })),
                });
            } catch (error) {
                asked = null;
                throw error;
            }
        })());
    };
    // The story component `i` stands in, among those inspected, and the number of its first one.
    const storyOf = ({ stories }, i) => {
        let first = 0;
        for (const story of stories) {
            if (i < first + story.components.length) return { story, first };
            first += story.components.length;
        }
        throw Error('Unknown component');
    };
    const sourceRange = async (r) => {
        if (!active) return null;
        if (!Array.isArray(r) || r.length !== 2) throw Error('Invalid source range');
        const start = BigInt(r[0]),
            length = BigInt(r[1]);
        const { source } = await inspectionData();
        if (start < 0n || length < 0n || start + length > BigInt(source.length))
            throw Error('Source range outside snapshot');
        const n = Number(length > 4096n ? 4096n : length),
            bytes = source.subarray(Number(start), Number(start) + n);
        // Exact byte display, preserving newline encodings and invalid/NUL bytes.
        let display = '';
        for (const b of bytes)
            display +=
                b === 10
                    ? '\\n\n'
                    : b === 13
                      ? '\\r'
                      : b === 9
                        ? '\\t'
                        : b >= 32 && b < 127
                          ? String.fromCharCode(b)
                          : '\\x' + b.toString(16).padStart(2, '0');
        return `Source ${data.sourceId}, revision ${data.revision}, bytes [${start}, ${start + length})\n${display}${length > 4096n ? '\n[truncated after 4096 bytes]' : ''}`;
    };
    const line = (label, value, parent = inspector) => {
        const p = document.createElement('p');
        const strong = document.createElement('strong');
        strong.textContent = label + ': ';
        p.append(strong, document.createTextNode(value));
        parent.append(p);
        if (label.endsWith('refused')) editorHost?.report?.(window, `${label}: ${value}`);
    };
    const action = (label, fn, parent = inspector) => {
        const b = document.createElement('button');
        b.textContent = label;
        b.addEventListener('click', (event) => {
            if (active) fn(event);
        });
        parent.append(b);
        return b;
    };
    // A part of the inspector that reads the whole snapshot (inspectionData), written by `write`
    // when first opened: nothing is asked for until somebody looks. A refusal asks again when it is
    // opened again.
    const opened = (title, write) => {
        const details = document.createElement('details'),
            summary = document.createElement('summary'),
            body = document.createElement('div');
        let asking = false,
            written = false;
        summary.textContent = title;
        details.append(summary, body);
        details.addEventListener(
            'toggle',
            async () => {
                if (!details.open || asking || written) return;
                asking = true;
                body.replaceChildren();
                try {
                    const answer = await inspectionData();
                    if (!active || !details.isConnected) return;
                    write(answer, body);
                    written = true;
                } catch (error) {
                    if (active && details.isConnected)
                        line('Inspection refused', error.message, body);
                } finally {
                    asking = false;
                }
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        return details;
    };
    // A button that shows the bytes of a source range in the excerpt.
    const sourceAction = (label, range, parent) =>
        action(
            label,
            async ({ currentTarget }) => {
                try {
                    const text = await sourceRange(range);
                    if (active && currentTarget.isConnected) excerpt.textContent = text;
                } catch (error) {
                    if (active && currentTarget.isConnected)
                        line('Inspection refused', error.message);
                }
            },
            parent,
        );
    const exact = (r) => (r[2] ? '-' : '') + r[0] + '/' + r[1];
    const formatValue = (v) => {
        if (v === null) return 'absent';
        if (typeof v === 'boolean') return String(v);
        if (Object.hasOwn(v, 'bytes'))
            return JSON.stringify(decode(v.bytes)) + ' (UTF-8 bytes: ' + v.bytes + ')';
        if (Object.hasOwn(v, 'list')) return '[' + v.list.map(formatValue).join(', ') + ']';
        if (Object.hasOwn(v, 'rgb')) return '#' + v.rgb.toString(16).padStart(6, '0');
        if (Object.hasOwn(v, 'coefficients'))
            return (
                ['Number', 'Length', 'Percentage', 'Angle'][v.kind] +
                ' [' +
                v.coefficients.map(exact).join(', ') +
                ']'
            );
        return `Content input ${v.ordinal}, caller ${v.identity}/${v.version} (opaque source reference)`;
    };
    // Whose definition a call runs, as its record tells: none for a problem's stand-in.
    const implementation = (call) =>
        call.problem === true
            ? "a problem's stand-in; no command runs"
            : `${call.library === true ? "a library's" : "this document's"} Lua definition`;
    const clearInspection = () => {
        geometry.clear();
        selected = null;
        buttons.forEach((b) => b.setAttribute('aria-pressed', 'false'));
        inspector.replaceChildren();
        excerpt.textContent = '';
    };
    const clear = () => {
        if (!active) return;
        editClear();
        clearInspection();
    };
    // Inspects the call that components [component, end) are.
    const inspect = ([component, end]) => select({ publication: pageToken, component, end });
    const chooses = (call) => () => inspect(call);
    // What component `i` is a call of: the command as written, the definitions it went through,
    // its inputs, and the calls about it and in it.
    const writeCall = (i, inspected, body) => {
        const { story, first } = storyOf(inspected, i),
            { components, calls } = story,
            [number, , parent, end] = components[i - first],
            call = calls[number],
            route = call.route,
            inspects = (k) => chooses([first + k, first + components[k][3]]);
        line('Written command', decode(route[0].name), body);
        line('Implementation', implementation(call), body);
        line(
            'Occurrence',
            `${i}; source call ${number} (${call.appearances} appearance(s)); evaluation ${data.evaluation}; publication ${data.publication}`,
            body,
        );
        line(
            'Source',
            `${data.sourceId} / revision ${data.revision} / length ${data.sourceLength}; invocation [${call.invocation[0]}, +${call.invocation[1]})`,
            body,
        );
        line(
            'Definition route',
            route.map((d) => decode(d.name) + ' #' + d.ordinal).join(' → '),
            body,
        );
        if (parent !== null) action('Select parent', inspects(parent), body);
        for (let child = i - first + 1; child < end; child = components[child][3])
            action(
                `Inspect child ${first + child}: ${decode(calls[components[child][0]].route[0].name)}`,
                inspects(child),
                body,
            );
        sourceAction('Show invocation source', call.invocation, body);
        // A library's setup lives in its own file, not this document's source.
        if (data.setup && !call.library && !call.problem)
            sourceAction('Show setup source', data.setup, body);
        for (const f of call.fields) {
            line(
                decode(f.name) +
                    ' · ' +
                    [
                        'String',
                        'Boolean',
                        'Number',
                        'Length',
                        'Percentage',
                        'Angle',
                        'Content',
                        'Symbol',
                        'Colour',
                        'Paint',
                        'Geometry',
                        'List',
                    ][f.type] +
                    ' · ' +
                    ['supplied', 'defaulted', 'absent'][f.presence],
                formatValue(f.value),
                body,
            );
            if (f.origin) sourceAction('Show input source: ' + decode(f.name), f.origin, body);
        }
    };
    // How component `i` is set, and what of its story contributes to it: the mappings of the
    // components that stand in it, nearest owners as they are, with no ancestry in each.
    const writeContributors = (i, inspected, body) => {
        const { story, first } = storyOf(inspected, i),
            from = i - first,
            end = story.components[from][3],
            within = (m) => m.component !== null && m.component >= from && m.component < end,
            evidence = story.paragraphs
                .flatMap((p, paragraph) =>
                    story.mappings
                        .slice(p[4], p[4] + p[5])
                        .filter(within)
                        .map((m) => ({ ...m, paragraph })),
                )
                .sort((a, b) => a.component - b.component),
            contexts = new Set(evidence.map((m) => m.context));
        line(
            'Presentation',
            contexts.size > 1
                ? 'Multiple resolved contexts (shown below)'
                : 'Resolved receiving context',
            body,
        );
        for (const id of contexts) {
            const s = story.contexts[id];
            line(
                `Context ${id}`,
                `${s.pt}pt; exact ${exact(s.exact)} inch; requested family ${JSON.stringify(decode(s.family))}; supplied native font resources; ${decode(s.language)}; ${s.bold ? 'bold' : 'normal'} / ${s.italic ? 'italic' : 'upright'}${s.strike ? ' / strike' : ''}; suppliers [domain, rank, contribution, em basis] ${JSON.stringify(s.suppliers)}`,
                body,
            );
        }
        line(
            'Contributors',
            `${evidence.length} records, including suppressed whitespace; authored/generated/source-trivia are separate domains.${evidence.length > 64 ? ' The first 64:' : ''}`,
            body,
        );
        const origins = document.createElement('pre');
        origins.textContent = JSON.stringify(evidence.slice(0, 64), null, 2);
        body.append(origins);
    };
    const select = (target) => {
        if (
            !active ||
            (editorHost && !associated()) ||
            !target ||
            target.publication !== pageToken ||
            !integer(target.component) ||
            !integer(target.end) ||
            target.end <= target.component ||
            target.end > geometry.componentCount
        )
            return false;
        clear();
        const { component, end } = target;
        let shows = false;
        try {
            shows = geometry.select(data.texts.shows(component, end));
        } catch (error) {
            line('Inspection refused', error.message);
            return false;
        }
        ++inspections;
        selected = component;
        buttons[component]?.setAttribute('aria-pressed', 'true');
        line('Component', String(component));
        line(
            'Editing',
            data.native.edits
                ? 'Component selection grants no edit authority. Click one explicitly forwarded Text supplier.'
                : 'Generated component; direct editing not enabled. Input dependencies do not imply an inverse edit.',
        );
        if (!shows) line('Visible coverage', 'Empty; no document placeholder or caret.');
        const call = opened('The call', (inspected, body) => writeCall(component, inspected, body));
        inspector.append(
            call,
            opened('Presentation and contribution ranges', (inspected, body) =>
                writeContributors(component, inspected, body),
            ),
        );
        // A page opened by itself shows its inspector and has all of it. The editor hides it.
        call.open = !rawEditorHost;
        return true;
    };
    // There each component also has its button, the keyboard's way to it.
    if (!rawEditorHost)
        try {
            let first = 0;
            for (const { components, calls } of (await inspectionData()).stories) {
                for (const [i, [call, , , end]] of components.entries()) {
                    const b = action(
                        `${first + i}: ${decode(calls[call].route[0].name)} · source call ${call}`,
                        chooses([first + i, first + end]),
                        nav,
                    );
                    b.setAttribute('aria-pressed', 'false');
                    buttons.push(b);
                }
                first += components.length;
            }
        } catch (error) {
            line('Inspection refused', error.message);
        }
    root.querySelector('#clear').addEventListener('click', clear);
    // A selection made by unit (a double click's word, a triple click's paragraph, a Ctrl+click's
    // sentence): dragging from it and Shift+click extend it by that unit, from the unit first
    // selected. It holds while the selection it made stands.
    let unitSelection = null;
    let nativeSelection = null,
        // A finger's selection handles and menu (native_touch.js), following the selection.
        touchSelection = null,
        dragging = false,
        inputSink = null,
        marginPlace = null,
        preferredX = null,
        inputTransport = null;
    const editable = Boolean(data.native.edits);
    // Headers and footers on the page (EDITING "Headers and footers on the page"): as in Word, a
    // double click takes their text's caret, and the page's other text dims while it holds it;
    // Escape or a click in that text goes back. Where a page shows none, a double click in its
    // margin holds a caret there (`marginPlace`) and the first key typed writes it.
    const marginOf = (id) => {
        const { page, target } = geometry.stop(id),
            field = data.texts.story(target)?.margin;
        return field ? { page, field } : null;
    };
    const marginNow = () => (nativeSelection ? marginOf(nativeSelection.focus) : marginPlace);
    const pageMargins = (page) => {
        const m = editorHost?.margins?.(window, page);
        return m && [m.width, m.height, m.top, m.bottom, m.left, m.right].every(Number.isFinite)
            ? m
            : null;
    };
    // The page under a press and the press's place on it, inches from its top left.
    const pagePoint = (event) => {
        const svg = event.target?.closest?.('svg.page');
        const page = litrynCurrentPaint?.pages.findIndex((p) => p.svg === svg) ?? -1;
        const matrix = page < 0 ? null : svg.getScreenCTM?.();
        if (!matrix) return null;
        const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(matrix.inverse());
        return Number.isFinite(at.x) && Number.isFinite(at.y) ? { page, x: at.x, y: at.y } : null;
    };
    const SVG = 'http://www.w3.org/2000/svg';
    function marginShade() {
        for (const old of document.querySelectorAll('[data-margin-shade]')) old.remove();
        const at = marginNow();
        const svg = at && litrynCurrentPaint?.pages[at.page]?.svg;
        const m = svg && pageMargins(at.page);
        if (!m) return;
        const band = at.field === 'header' ? [0, m.top] : [m.height - m.bottom, m.height];
        const shade = document.createElementNS(SVG, 'path');
        shade.setAttribute('data-margin-shade', at.field);
        shade.setAttribute(
            'd',
            `M0 0H${m.width}V${m.height}H0Z M0 ${band[0]}H${m.width}V${band[1]}H0Z`,
        );
        shade.setAttribute('fill', '#fff');
        shade.setAttribute('fill-opacity', '0.6');
        shade.setAttribute('fill-rule', 'evenodd');
        shade.setAttribute('pointer-events', 'none');
        svg.append(shade);
        if (nativeSelection) return;
        // The held caret where the text will stand: centred, at the side of the header's area
        // nearest the text (LANGUAGE "Headers and footers").
        const x = (m.left + m.width - m.right) / 2,
            y = at.field === 'header' ? (m.top * 2) / 3 - 0.15 : m.height - (m.bottom * 2) / 3;
        const caret = document.createElementNS(SVG, 'line');
        caret.setAttribute('data-margin-shade', 'caret');
        for (const [name, value] of [
            ['x1', x],
            ['x2', x],
            ['y1', y],
            ['y2', y + 0.15],
            ['stroke', 'currentColor'],
            ['stroke-width', 0.01],
            ['pointer-events', 'none'],
        ])
            caret.setAttribute(name, String(value));
        svg.append(caret);
    }
    const editClear = (keepPaint = false) => {
        inputTransport?.selectionChanged();
        nativeSelection = null;
        marginPlace = null;
        preferredX = null;
        dragging = false;
        if (!keepPaint) geometry.editClear();
        marginShade();
        touchSelection?.update();
    };
    // The person took the caret away (Escape, a press on no text, Document Settings): a later
    // publication of this same revision brings none back.
    const dropCaret = () => {
        editClear();
        shownStops = null;
        litrynShownCaret = {
            document: litrynDocumentId(),
            revision: data.revision,
            places: null,
            column: null,
        };
        editorHost?.dropped(window);
    };
    // Copy, or Cut, of the selection through the editor (Ctrl+C/X, the sink's own copy and cut, a
    // finger's menu).
    const toClipboard = (cut) => {
        // While an edit lands or pages complete, it waits for the selection the page shows next.
        const waits = pendingInput() || !!editorHost?.settling(window);
        if (inputTransport?.observe().hasIntent || (editController && !waits)) {
            editorHost?.report?.(window, 'Clipboard refused: finish pending native input first.');
            return;
        }
        if (!editorHost || !(waits || window.litrynPreview?.commandSelection(pageToken))) {
            editorHost?.report?.(window, 'Clipboard refused: select current native text.');
            return;
        }
        if (cut) litrynView.act();
        void editorHost.clipboard(window, cut);
    };
    const editHit = (result) => {
        if (!editable) return;
        const messages = [
            'Generated output; no edit lens.',
            '',
            'Authored provenance exists without an admitted visual editing capability.',
            'Repeated source input; direct editing requires an explicit repeat policy.',
            'Multiple visual suppliers; no native caret is inferred.',
        ];
        if (!result?.caret) {
            line(
                'Editing',
                messages[result?.editState || 0] || 'No exact native cluster-edge caret.',
            );
            return;
        }
        line(
            'Editing',
            `Admitted source target ${result.caret.target}; native cluster-edge caret/range.`,
        );
    };
    // Native stops and lines are in a frame's local coordinates. The parent states each frame's
    // matrix from the graph of this revision; only a singular frame is refused, with its reason. A
    // page with a transform and no list yet refuses too: the list arrives with that same graph.
    // Until that list arrives (or the parent settles that none will), such a page is not ready for
    // keys that need its stops: edit keys are handed to the parent's pending input, which applies
    // them at the exact caret once the page is ready; other keys and clicks are refused visibly.
    let frameList = null,
        framesGiven = null,
        framesSettled = false,
        textRefused = null;
    const framesPending = () => !alone && !framesSettled && geometry.unmapped();
    const refusedStop = (id) => {
        if (alone) return false;
        if (!frameList) return geometry.unmapped();
        return geometry.frameOfStop(geometry.stop(id))?.state === 'refused';
    };
    const updating = 'Document updating: this page is not yet placed; wait for its caret.';
    const refuseStop = (id) => {
        if (!frameList || !textRefused) {
            const why = framesPending()
                ? updating
                : 'This page has no frame positions; its text stays editable in Source.';
            if (editorHost) editorHost.report?.(window, why);
            else line('Edit refused', why);
            return;
        }
        textRefused(geometry.frameOfStop(geometry.stop(id))?.id ?? null);
    };
    // Navigation moves among stops, which need no frame: before the page is placed a move is
    // made and painted once placed, where setFrameMap checks it as it checks a relocated caret.
    // Into a refused frame it is refused visibly.
    const navigable = (next) => {
        if (next === null) return false;
        // A caret key keeps to the text it is in: the body, or one page's header or footer.
        const to = marginOf(next),
            from = marginNow();
        if (to?.page !== from?.page || to?.field !== from?.field) return false;
        if (framesPending() || !refusedStop(next)) return true;
        refuseStop(next);
        return false;
    };
    // While an edit lands, the editor's continuation takes what is typed meanwhile
    // (EDITOR_APP "One keyboard owner").
    const pendingInput = () => !!editorHost && (!!editController || editorHost.continuing(window));
    // A key the page cannot take here and now goes to the editor, which carries it to the page's
    // next caret or says why it cannot: while an edit lands, or with no caret on a page being
    // replaced (EDITOR_APP "One keyboard owner").
    const handOver = () => !!editorHost && (pendingInput() || !nativeSelection);
    // An edit is handed over too while the editor answers other work on the text shown (its
    // pages completed): it lands at the caret the page shows next.
    const handOverEdit = () => handOver() || (!!editorHost && editorHost.settling(window));
    // A key that no in-flight edit or caret can take is refused visibly, never dropped.
    const refuseKey = () => {
        const why =
            editController || pendingInput()
                ? 'Document updating: the key was refused while an edit lands.'
                : 'No native caret: the key was refused. Click text to place one.';
        if (editorHost) editorHost.report?.(window, why);
        else line('Edit refused', why);
    };
    // The part of the view nothing covers: less what the editor lays over its top and left edges,
    // its rulers, as the document's scroll padding says.
    const clearView = () => {
        const { clientWidth, clientHeight, style } = document.documentElement;
        const left = parseFloat(style.scrollPaddingLeft) || 0,
            top = parseFloat(style.scrollPaddingTop) || 0;
        return { left, top, width: clientWidth - left, height: clientHeight - top };
    };
    // The view scrolls the least that shows the caret (a selection's moving end) with about two
    // lines round it, in this page's own window only, the editor round the frame staying where it
    // is (EDITOR_APP "The caret"). A caret not drawn yet (its frame not placed) is shown once it
    // is drawn. A view the person has scrolled since they last acted stays (litrynView). It is
    // shown in the next frame, before that frame draws: the task that placed the caret wrote the
    // page, and nothing reads layout after that in the same task. A publication that takes this
    // one's place before then shows it instead (`adopted`).
    let revealing = 0;
    const revealCaret = () => {
        litrynShownCaret.reveal = true;
        if (!revealing) revealing = requestAnimationFrame(revealNow);
    };
    const revealNow = () => {
        revealing = 0;
        if (!active) return;
        litrynShownCaret.reveal = false;
        if (litrynView.left()) return;
        const c = root.querySelector('[data-native-edit=caret]')?.getBoundingClientRect();
        litrynShownCaret.reveal = !c;
        if (!c) return;
        const { left, top, width, height } = clearView();
        const line = Math.max(c.height, c.width);
        const by = (low, high, extent, margin) => {
            const m = Math.max(0, Math.min(margin, (extent - (high - low)) / 2));
            return low - m < 0
                ? low - m
                : high + m > extent
                  ? Math.min(low - m, high + m - extent)
                  : 0;
        };
        const dx = by(c.left - left, c.right - left, width, line),
            dy = by(c.top - top, c.bottom - top, height, 2 * line);
        if (!dx && !dy) return;
        window.scrollBy(dx, dy);
        litrynView.placed();
    };
    // The keyboard comes to the caret: the editor gives this page's frame the focus, then its
    // input takes it. A sandboxed frame focuses its own input only while it holds the focus or
    // on a press (here or in the editor round it): a caret placed with neither, the editor's
    // window in the background, takes the keyboard when the window comes forward with this
    // frame focused.
    let keyboardWanted = false;
    // Focused already (keys typed in a row), the input is not focused again, which would read the
    // page's style after the page was written.
    const focusOnce = () => {
        if (inputSink && (document.activeElement !== inputSink || !document.hasFocus()))
            inputSink.focus({ preventScroll: true });
    };
    const focusSink = () => {
        keyboardWanted = false;
        focusOnce();
        inputTransport?.position();
        return true;
    };
    // Whether the input took the keyboard. `person`: the selection is the person's own, by a press
    // or a key on this page, which takes the editor's pane too; one the page moves by itself (a
    // restore on install or adoption, a reveal, a placement the editor asked for) leaves the pane
    // where it is.
    const takeKeyboard = (person = false) => {
        keyboardWanted = false;
        // The editor leaves the keyboard in a field or list of its own the person has gone to
        // since, press or not: their keys go where they put them.
        if (editorHost?.selection(window, person) === false) return false;
        const pressed = navigator.userActivation?.isActive ?? true;
        if (!editorHost || document.hasFocus() || pressed) return focusSink();
        keyboardWanted = true;
        return false;
    };
    // The window and keyboard sink outlive each publication. Retiring it must
    // release their callbacks and the snapshot those callbacks close over.
    const listening = { signal: litrynPreviewLifetime.listeners.signal };
    const regainFocus = () => {
        if (keyboardWanted && (nativeSelection || marginPlace) && !editController) focusSink();
    };
    window.addEventListener('focus', regainFocus, listening);
    // The place in the text under a press, on this page or on what it last showed while the edit it
    // sent lands.
    let shownStops = null;
    const pressed = (event) => geometry.pressed(event, shownStops);
    // Whether the keyboard came with the selection; `person` as takeKeyboard's.
    const setRange = (a, f, vertical = false, activate = true, person = true) => {
        const next = geometry.editRange(a, f);
        const x = geometry.stop(next.focus).x;
        inputTransport?.selectionChanged();
        nativeSelection = next;
        shownStops = [a, next.focus];
        if (!vertical) preferredX = x;
        litrynShownCaret = {
            document: litrynDocumentId(),
            revision: data.revision,
            places: [geometry.stopPlace(a), geometry.stopPlace(next.focus)],
            column: preferredX,
        };
        marginPlace = null;
        marginShade();
        touchSelection?.update();
        if (!activate) return false;
        const took = takeKeyboard(person);
        pane.dataset.inputFocused = String(
            document.hasFocus() && document.activeElement === inputSink,
        );
        return took;
    };
    const submit = async (
        value,
        action = 0,
        expected = nativeSelection,
        encoded = null,
        selection = expected,
        typed = false,
        word = false,
        source = '',
    ) => {
        if (!active) return;
        if (!nativeSelection || editController || nativeSelection !== expected) {
            if (nativeSelection && !editController)
                line('Edit refused', 'The selection changed before the edit was sent.');
            else refuseKey();
            return;
        }
        if (!value.isWellFormed() || /[\x00-\x08\x0b-\x1f\x7f]/.test(value)) {
            line('Edit refused', 'Committed Unicode text without unsupported controls required.');
            return;
        }
        const bytes = encoded ?? new TextEncoder().encode(value);
        if (
            action
                ? bytes.length ||
                  (action !== 1 &&
                      selection === expected &&
                      (!selection.collapsed || selection.anchor !== selection.focus))
                : selection.collapsed && !bytes.length && !source
        )
            return;
        if (!action) window.litrynCaret?.inserted(value);
        let continuing = false;
        try {
            const parts = new URL(artifactUrl).pathname.split('/');
            if (parts.length !== 6 || parts[2] !== 'artifact')
                throw Error('Edit host association unavailable');
            const ids = [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                selection.target,
                selection.anchor,
                selection.focus,
            ];
            if (editorHost) {
                // Not disabled: a key the host's pending input does not take reaches this page,
                // which refuses it visibly (refuseKey) instead of losing it to a disabled sink.
                const sending = (editController = new AbortController());
                const reply = await editorHost.submit(
                    window,
                    ids.map(String),
                    action,
                    value,
                    typed,
                    word,
                    () => {
                        if (editController === sending) editController = null;
                    },
                    source,
                );
                continuing = reply.continuing === true;
                if (reply.committed) {
                    window.litrynPreview.retire(pageToken, true);
                    return;
                }
                return;
            }
            if (bytes.length > 0xffffffff - 96) throw Error('Edit exceeds the request size.');
            const request = new Uint8Array(96 + bytes.length),
                v = new DataView(request.buffer);
            v.setUint32(0, 4);
            v.setUint32(4, request.length);
            ids.forEach((n, i) => v.setBigUint64(8 + 8 * i, BigInt(n)));
            v.setUint32(88, bytes.length);
            v.setUint32(92, action);
            request.set(bytes, 96);
            editController = new AbortController();
            const timer = setTimeout(() => editController?.abort(), 30000);
            let response;
            try {
                response = await fetch(new URL('../../../edit', location.href), {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/octet-stream' },
                    body: request,
                    signal: editController.signal,
                });
            } finally {
                clearTimeout(timer);
            }
            if (!response.ok)
                throw Error(
                    'Native range refused; source unchanged unless host reports a committed derived failure.',
                );
            const reply = await response.json();
            if (reply.committed) {
                window.litrynPreview.retire(pageToken);
                return;
            }
        } catch (error) {
            if (active) line('Edit refused', error.message);
        } finally {
            editController = null;
            // Unless the person has gone elsewhere since.
            if (active && !continuing && associated() && document.hasFocus())
                inputSink.focus({ preventScroll: true });
        }
    };
    // The stop a deletion from `focus` reaches, or null at a text's edge. By word it takes the
    // text to the word edge Ctrl+Left or Ctrl+Right reaches in the caret's own text; with none
    // there (a text's edge) it deletes as the plain key does, joining paragraphs.
    const deletionStop = (focus, forward, word) => {
        const edge = word ? geometry.wordMove(focus, forward ? 1 : 0) : null;
        return edge !== null && geometry.stop(edge).target === geometry.stop(focus).target
            ? edge
            : geometry.adjacent(focus, forward);
    };
    // The page still pending a deletion from the caret reaches, the one beside the caret's (what
    // it deletes may stand there, where its text holds no stop yet); null when it reaches none.
    const deletionWaits = (forward, word) => {
        if (!litrynPreviewLifetime.pendingPages || !nativeSelection?.collapsed) return null;
        const { focus } = nativeSelection,
            direction = forward ? 1 : 0;
        const next = word
            ? geometry.wordMove(focus, direction)
            : geometry.move(focus, direction, geometry.stop(focus).x);
        return geometry.passesPending(focus, next) ||
            (word && forward && geometry.endsBeforePending(next))
            ? Math.max(0, geometry.stop(focus).page + (forward ? 1 : -1))
            : null;
    };
    // Backspace (forward false) or Delete at the selection, by character or by word: the page's
    // keys and a keyboard's deletion that names no key (an Android keyboard's `beforeinput`
    // `deleteContentBackward` or `deleteWordBackward` after key 229, EDITOR_APP "One
    // keyboard owner") alike.
    const removeAt = (forward, word = false) => {
        if (!active) return;
        const action = forward ? 3 : 2;
        if (handOverEdit()) {
            editorHost.pending(window, word ? 'word' : 'action', action);
            return;
        }
        if (!nativeSelection || editController) {
            refuseKey();
            return;
        }
        // Its neighbour's frame is unknown until the page is placed: the editor's
        // continuation takes the key and applies it at the caret then.
        if (nativeSelection.collapsed && framesPending()) {
            if (editorHost) editorHost.defer(window, action, word);
            else line('Edit refused', updating);
            return;
        }
        try {
            const waits = editorHost ? deletionWaits(forward, word) : null;
            if (waits !== null) {
                editorHost.complete(window, word ? 'word' : 'action', action, waits);
                return;
            }
            if (nativeSelection.collapsed) {
                const focus = nativeSelection.focus;
                const next = deletionStop(focus, forward, word);
                // Typed: held, its deletions are one Undo step (EDITOR_APP "Typing and Undo").
                if (next === null) {
                    void submit('', action, nativeSelection, null, nativeSelection, true, word);
                    return;
                }
                if (refusedStop(next)) {
                    refuseStop(next);
                    return;
                }
                // The key with the range to the stop it reaches: the session moves its far end
                // past a stop inside a grapheme (EDITING "Unicode boundaries").
                const deletion = geometry.editRange(focus, next, false);
                void submit('', action, nativeSelection, null, deletion, true, word);
                return;
            }
            void submit('');
        } catch (error) {
            line('Edit refused', error.message);
        }
    };
    const mac = /Mac|iPhone|iPad|iPod/.test(navigator.platform);
    if (editable) {
        inputSink = litrynKeyboard.sink;
        const paintFocus = () => {
            if (active)
                pane.dataset.inputFocused = String(
                    document.hasFocus() && document.activeElement === inputSink,
                );
        };
        for (const target of [inputSink, window])
            for (const type of ['focus', 'blur'])
                target.addEventListener(type, () => queueMicrotask(paintFocus), listening);
        pane.dataset.inputFocused = 'false';
        litrynKeyboard.bind(
            pageToken,
            {
                eligible: () => active && !editController && !!(nativeSelection || marginPlace),
                caretBounds: () =>
                    root.querySelector('[data-native-edit="caret"]')?.getBoundingClientRect(),
                // An empty margin holds the same opaque selection through committed input
                // as a text caret. A keydown alone never supplies its first text.
                selection: () => nativeSelection ?? marginPlace,
                submit: (value, selection, bytes, typed = false, source = '') => {
                    if (marginPlace && selection === marginPlace) {
                        const { page, field } = marginPlace;
                        dropCaret();
                        editorHost.marginTyped(window, page, field, value);
                        return;
                    }
                    void submit(value, 0, selection, bytes, selection, typed, false, source);
                },
                report: line,
                pending: () => !marginPlace && handOverEdit(),
                forward: editorHost
                    ? (kind, value) => editorHost.pending(window, kind, value)
                    : null,
                remove: removeAt,
            },
            litrynPreviewLifetime.listeners.signal,
        );
        // The window's one adapter: what this publication asks of it, only while it is shown.
        const shared = litrynKeyboard.transport;
        inputTransport = Object.freeze({
            cancel: () => associated() && shared.cancel(),
            position: () => associated() && shared.position(),
            selectionChanged: () => associated() && shared.selectionChanged(),
            moved: () => associated() && shared.moved(),
            keydown: (event) => shared.keydown(event),
            observe: () => shared.observe(),
        });
        const clipboard = (event) => {
            if (!associated()) return;
            event.preventDefault();
            if (!event.isTrusted || !active) return;
            toClipboard(event.type === 'cut' || event.key?.toLowerCase() === 'x');
        };
        for (const type of ['copy', 'cut']) inputSink.addEventListener(type, clipboard, listening);
        if (editorHost)
            inputSink.addEventListener(
                'drop',
                (event) => {
                    if (event.isTrusted && associated())
                        editorHost.report?.(
                            window,
                            'Visual drop is not supported. Use Paste for plain text.',
                        );
                },
                listening,
            );
        if (editorHost)
            inputSink.addEventListener(
                'beforeinput',
                (event) => {
                    if (!associated() || !HISTORY_INPUT.includes(event.inputType)) return;
                    event.preventDefault();
                    if (
                        event.isTrusted &&
                        !event.isComposing &&
                        !inputTransport.observe().hasIntent
                    )
                        editorHost.history(window, event.inputType === 'historyRedo');
                },
                { capture: true, ...listening },
            );
        // The input's place follows the caret when the window resizes or the editor scales the
        // pages without a scroll (a pinch, `litryn-view`).
        for (const type of ['resize', 'litryn-view'])
            addEventListener(type, () => inputTransport?.position(), listening);
        let restTimer = 0;
        const onKey = (event) => {
            if (!associated()) return;
            if (event.isTrusted && litrynHeldPress && event.key === 'Escape') litrynHoldPress(null);
            const caretKey = litrynCaretKey(event);
            if (caretKey && editorHost) editorHost.typed(window, caretKey);
            else if (caretKey) {
                // A page shown alone rests as the editor does (core/typing_rest.ts).
                window.litrynCaret?.typed(caretKey);
                clearTimeout(restTimer);
                restTimer = setTimeout(() => window.litrynCaret?.rested(), 400);
            }
            if (inputTransport.keydown(event)) return;
            if (editorHost?.keydown(window, event)) return;
            if (event.key === 'Escape') {
                // Taken already, the canvas chooses the text's frame once what is typed has landed.
                const chosen = event.defaultPrevented && pendingInput();
                event.preventDefault();
                if (chosen) return;
                if (pendingInput()) editorHost.pending(window, 'cancel');
                dropCaret();
                return;
            }
            // A caret key moves the caret here, or is carried while an edit lands (EDITOR_APP
            // "One keyboard owner").
            const move = caretMove(event);
            if (move !== null) {
                event.preventDefault();
                if (!move || !event.isTrusted || event.isComposing || !active) return;
                if (handOver()) editorHost.pending(window, 'move', move);
                else if (!nativeSelection || editController || preferredX === null) refuseKey();
                else moveCaret(move);
                return;
            }
            if (event.key === 'Enter') {
                event.preventDefault();
                if (
                    event.isTrusted &&
                    !event.isComposing &&
                    !event.ctrlKey &&
                    !event.altKey &&
                    !event.metaKey &&
                    active
                ) {
                    // Enter a new paragraph; Shift+Enter a line break, written `\newline` (the
                    // braces end the name before whatever follows), each an Undo step of its own.
                    const lineBreak = event.shiftKey;
                    if (handOverEdit()) {
                        if (lineBreak) editorHost.pending(window, 'break');
                        else editorHost.pending(window, 'action', 1);
                    } else if (!nativeSelection || editController) refuseKey();
                    else if (lineBreak) void submit('\n', 0);
                    else void submit('', 1);
                }
                return;
            }
            if (event.key === 'Backspace' || event.key === 'Delete') {
                event.preventDefault();
                const word = deletesWord(event);
                if (
                    event.isTrusted &&
                    !event.isComposing &&
                    active &&
                    (word || (!event.ctrlKey && !event.altKey && !event.metaKey))
                )
                    removeAt(event.key === 'Delete', word);
                return;
            }
            if (event.ctrlKey || event.altKey || event.metaKey) {
                // The browser's paste, and with Shift its paste of the text alone.
                if (chordLetter(event) === 'v') return;
                const letter = controlLetter(event);
                event.preventDefault();
                if (letter === 'a') {
                    if (!event.isTrusted || event.isComposing || !active) return;
                    if (handOver()) editorHost.pending(window, 'move', STORY_MOVE);
                    else selectStory();
                } else if (letter === 'c' || letter === 'x') clipboard(event);
                return;
            }
        };
        inputSink.addEventListener('keydown', onKey, listening);
    }

    const paragraphTexts = ({ stories }) =>
        stories.flatMap(({ text, paragraphs }) =>
            paragraphs.map(([start, length]) =>
                decoder.decode(text.subarray(start, start + length)),
            ),
        );
    nav.append(
        opened(
            'Read-only logical text transcript (not a geometry or caret surface)',
            (inspected, body) => {
                const transcript = document.createElement('pre');
                transcript.textContent = paragraphTexts(inspected).join('\n\n');
                body.append(transcript);
            },
        ),
    );
    // The last problemMarks request, drawn again once the frames are placed.
    let markRequest = null;
    const drawMarks = () => {
        const { typing, sourceCaret, boxes } = markRequest;
        let caret = null;
        try {
            caret = typing && nativeSelection ? geometry.stop(nativeSelection.focus) : null;
        } catch {
            caret = null;
        }
        // Source's caret, asked for with the first mark it could touch.
        let byte;
        const slack = 4294967296n / 72n,
            written = ([start, length]) => {
                if (byte === undefined) byte = typing && !caret ? sourceCaret() : null;
                return byte !== null && byte >= start && byte <= start + length;
            };
        geometry.marks(
            (component, page, boxes) =>
                written(data.texts.standin(component)) ||
                (caret?.page === page &&
                    boxes.some(
                        ([left, top, right, bottom]) =>
                            caret.x >= left - slack &&
                            caret.x <= right + slack &&
                            caret.top < bottom &&
                            caret.bottom > top,
                    )),
            // A problem's box touching the caret waits as its stand-in's mark does.
            boxes.filter(
                (mark) =>
                    !written(mark.invocation) &&
                    !(
                        caret?.page === mark.page &&
                        Number(caret.x) / 4294967296 >= mark.box[0] - 0.05 &&
                        Number(caret.x) / 4294967296 <= mark.box[2] + 0.05 &&
                        Number(caret.top) / 4294967296 < mark.box[3] + 0.05 &&
                        Number(caret.bottom) / 4294967296 > mark.box[1] - 0.05
                    ),
            ),
        );
    };
    const inspectPointer = (event) => {
        if (!active) return;
        let result;
        try {
            result = geometry.point(event);
        } catch (error) {
            clear();
            line('Inspection refused', error.message);
            return;
        }
        if (result?.pending !== undefined) {
            // The caret stays where it is shown: a key pressed while the press waits, waits too.
            clearInspection();
            line('Page updating', 'This page is still being laid out; a press on it waits for it.');
            return result;
        }
        // The outermost calls about what is pressed, each once.
        const calls = [
            ...new Map(
                (result?.ids ?? []).map((id) => data.texts.outermost(id)).map((c) => [c[0], c]),
            ).values(),
        ];
        if (calls.length === 1 && !result.ordinary) {
            inspect(calls[0]);
            // A problem's stand-in: the editor offers its problems and their fixes there.
            const written = data.texts.standin(calls[0][0]);
            if (written) editorHost?.problem(window, written, event.clientX, event.clientY);
        } else {
            clear();
            // A problem's box where no text is: the editor offers its problems there.
            const boxed =
                !calls.length && !result?.caret
                    ? geometry.boxAt(event.clientX, event.clientY)
                    : null;
            if (boxed) editorHost?.problem(window, boxed, event.clientX, event.clientY);
            if (calls.length) {
                line(
                    'Ambiguous inspection',
                    'Overlapping text or several component contributors. No editable owner is inferred.',
                );
                for (const call of calls) action(`Inspect candidate ${call[0]}`, chooses(call));
            }
        }
        if (result?.native) line('Native hit', result.native);
        try {
            editHit(result);
        } catch (error) {
            clear();
            line('Edit inspection refused', error.message);
        }
        return result;
    };
    // The first and last caret positions of the text stop `id` stands in, a story's or one note's,
    // which Ctrl+A selects between (generated text has none, so it is never selected).
    const storyEdges = (id) => {
        const start = geometry.textEdge(id, false),
            end = geometry.textEdge(id, true);
        // A pending page's text holds no stop, so with pages pending past it an edge may stand on
        // one: it is known only once they are exact.
        const pending = litrynPreviewLifetime.pendingPages;
        const waits = (stop, beyond) =>
            !!pending && (stop === null || beyond(geometry.stop(stop).page).some(Boolean));
        return {
            start,
            end,
            startWaits: waits(start, (page) => pending.slice(0, page + 1)),
            endWaits: waits(end, (page) => pending.slice(page)),
        };
    };
    // A caret key whose move reaches a page still pending goes to the editor, which asks for that
    // page, the first of `count`, and then makes it here (EDITOR_APP "The caret"): the caret is
    // placed only on an exact page, never by a pending page's geometry.
    const awaitPages = (move, page, count = 1) => {
        if (!editorHost || !litrynPreviewLifetime.pendingPages) return false;
        const { press } = move;
        editorHost.complete(window, 'move', {
            key: move.key,
            shift: !!move.shift,
            unit: !!move.unit,
            ...(press ? { press } : {}),
            ...(Number.isSafeInteger(page) && page >= 0 ? { ask: [page, page + count] } : {}),
        });
        return true;
    };
    // The pages asked for where a text's edge waits, their first and how many: for its end (`last`)
    // the document's last page, where a story's mostly stands, for its start the first. Once they
    // are exact the key is made again; while the edge still waits it asks for them and as many
    // pages more, so a note's end on the first of n pages is known after log n. The exact ones are
    // asked for again because a page far from the view stays exact only while it is asked for.
    const pendingEdge = (last) => {
        const pending = litrynPreviewLifetime.pendingPages;
        const exact = last
            ? pending.length - 1 - pending.findLastIndex(Boolean)
            : pending.findIndex(Boolean);
        const count = Math.min(Math.max(1, 2 * exact), pending.length);
        return [last ? pending.length - count : 0, count];
    };
    // The page beside stop `id`'s, down or up: the one a line move past its page reaches.
    const besidePage = (id, down) => geometry.stop(id).page + (down ? 1 : -1);
    const selectStory = (move = STORY_MOVE) => {
        if (!nativeSelection || editController) {
            refuseKey();
            return;
        }
        try {
            const edges = storyEdges(nativeSelection.focus);
            if (
                edges &&
                (edges.startWaits || edges.endWaits) &&
                awaitPages(move, ...pendingEdge(!edges.startWaits))
            )
                return;
            if (edges && navigable(edges.start) && navigable(edges.end))
                setRange(edges.start, edges.end);
        } catch (error) {
            line('Selection refused', error.message);
        }
    };
    // PageDown (down) and PageUp: the caret a view's height on, below or above, at the column it
    // keeps, and the view with it, as Word moves (by lines, so across pages and frames). On the
    // story's last line PageDown goes to its end, on its first PageUp to its start.
    const pageMove = (move) => {
        const { shift } = move,
            down = move.key === 'PageDown';
        const focus = nativeSelection.focus;
        const { height } = clearView();
        const from = geometry.stopPoint(focus);
        let next = focus,
            reached = focus,
            edge = false;
        // A line at a time: at most a view's worth (a view holds fewer lines than this).
        for (let i = 0; i < 4096; ++i) {
            const stop = geometry.move(next, down ? 3 : 2, preferredX);
            // The view's worth of lines goes on to a page still pending: the move waits for it.
            if (
                geometry.passesPending(next, stop, down) &&
                awaitPages(move, besidePage(next, down))
            )
                return;
            if (stop === null) {
                edge = next === focus;
                break;
            }
            next = stop;
            const at = geometry.stopPoint(next);
            if (Math.abs(at.y - from.y) > height) break;
            reached = next;
        }
        // A view taller than the next line's step still moves a line.
        if (reached === focus) reached = next;
        if (edge) {
            const edges = storyEdges(focus);
            if (
                edges &&
                (down ? edges.endWaits : edges.startWaits) &&
                awaitPages(move, ...pendingEdge(down))
            )
                return;
            reached = (down ? edges?.end : edges?.start) ?? focus;
        }
        if (reached === focus || !navigable(reached)) return;
        setRange(shift ? nativeSelection.anchor : reached, reached, !edge);
        const to = geometry.stopPoint(reached);
        window.scrollBy(0, to.y - from.y);
        litrynView.placed();
    };
    // Ctrl+Down and Ctrl+Up: the next paragraph's start (the text's end in the last), or this
    // one's (the one before's at its start). With Shift, Down extends to this paragraph's end, then
    // to each next one's, so a selection holds whole paragraphs without the next one's start; an
    // empty one is its own end.
    const paragraphKey = (focus, down, shift) => {
        if (!down || !shift) return geometry.paragraphStep(focus, down);
        const end = (id) => geometry.unitRange(id, PARAGRAPH)?.end ?? id;
        const here = end(focus);
        if (geometry.stop(here).logical > geometry.stop(focus).logical) return here;
        return end(geometry.paragraphStep(focus, true) ?? focus);
    };
    // A caret key's move: an arrow (Ctrl+Left/Right by word, Ctrl+Up/Down by paragraph, Option
    // on a Mac, as Word moves) or Home/End, extending the selection with Shift.
    const moveCaret = (move) => {
        // Taken as the publication with its page was adopted, or else now.
        moveFocus(move);
        // The view follows the caret a key moved (EDITOR_APP "The caret"); Ctrl+A leaves it.
        if (move.key !== 'a') revealCaret();
    };
    const moveFocus = (move) => {
        const { key, shift, unit } = move;
        try {
            const focus = nativeSelection.focus;
            if (key === 'PageUp' || key === 'PageDown') {
                pageMove(move);
                return;
            }
            if (key === 'a' && unit) {
                selectStory(move);
                return;
            }
            if ((key === 'Home' || key === 'End') && unit) {
                const edges = storyEdges(focus);
                if (
                    edges &&
                    (key === 'End' ? edges.endWaits : edges.startWaits) &&
                    awaitPages(move, ...pendingEdge(key === 'End'))
                )
                    return;
                const next = edges && (key === 'End' ? edges.end : edges.start);
                if (navigable(next)) setRange(shift ? nativeSelection.anchor : next, next);
                return;
            }
            if (key === 'Home' || key === 'End') {
                // The line's first or last native caret position; Shift extends the selection's
                // focus there from its anchor, wherever that is, as a drag to that stop does.
                const next = geometry.lineEdge(focus, key === 'End');
                if (navigable(next)) setRange(shift ? nativeSelection.anchor : next, next);
                return;
            }
            const direction = CARET_ARROWS.indexOf(key);
            const word = unit && direction < 2;
            const paragraph = unit && direction >= 2;
            const next = word
                ? geometry.wordMove(focus, direction)
                : paragraph
                  ? paragraphKey(focus, direction === 3, shift)
                  : geometry.move(focus, direction, preferredX);
            // Up and Down, by lines or paragraphs, go on in page order.
            const waits =
                geometry.passesPending(focus, next, direction >= 2 ? direction === 3 : undefined) ||
                (key === 'ArrowRight' && geometry.endsBeforePending(next));
            if (waits && awaitPages(move, besidePage(focus, direction === 3 || direction === 1)))
                return;
            if (navigable(next))
                setRange(shift ? nativeSelection.anchor : next, next, direction >= 2 && !paragraph);
        } catch (error) {
            line('Navigation refused', error.message);
        }
    };
    // Selection units (native word, sentence and paragraph edges, never browser geometry).
    const WORD = 0,
        SENTENCE = 1,
        PARAGRAPH = 2;
    // The unit selection kept with the caret shown, the unit first selected by its stops' places,
    // as its column is: a later publication of the same revision (pages left pending completed)
    // takes it back with the caret (`keptUnit`), never one after an edit.
    const keepUnit = () => {
        const u = unitSelection;
        if (litrynShownCaret && u?.selection === nativeSelection)
            litrynShownCaret.unit = {
                kind: u.unit,
                places: [geometry.stopPlace(u.start), geometry.stopPlace(u.end)],
            };
    };
    // The unit selection `unit` the caret shown was made by, on the selection put back with it.
    const keptUnit = (unit) => {
        const [start, end] = unit?.places.map(geometry.stopAt) ?? [null, null];
        if (start === null || end === null) return;
        unitSelection = { unit: unit.kind, start, end, selection: nativeSelection };
        litrynShownCaret.unit = unit;
    };
    // The selection from the unit first selected to the one holding `caret`, as a drag or a
    // Shift+click extends it; false when the native edges do not hold that unit.
    const extendByUnit = (caret) => {
        const u = unitSelection;
        const r = geometry.unitRange(caret, u.unit);
        if (!r || refusedStop(r.start) || refusedStop(r.end)) return false;
        if (geometry.stop(r.start).logical >= geometry.stop(u.start).logical)
            setRange(u.start, r.end);
        else setRange(u.end, r.start);
        u.selection = nativeSelection;
        keepUnit();
        return true;
    };
    // Whether the stop `id` stands on the selection, its ends included, in its text's order.
    const notAfter = (p, q) =>
        p.target < q.target || (p.target === q.target && p.logical <= q.logical);
    const inSelection = (id) => {
        if (!nativeSelection || nativeSelection.collapsed) return false;
        try {
            const at = geometry.stop(id),
                a = geometry.stop(nativeSelection.anchor),
                f = geometry.stop(nativeSelection.focus);
            const [start, end] = notAfter(a, f) ? [a, f] : [f, a];
            return at.group === a.group && notAfter(start, at) && notAfter(at, end);
        } catch {
            return false;
        }
    };
    // Whether a press's point stands on the selection, asked before the press clears it.
    const onSelection = (event) => {
        try {
            const id = geometry.point(event)?.caret?.id;
            return id !== undefined && inSelection(id);
        } catch {
            return false;
        }
    };
    // The unit a click selects: a double click a word, a triple click (or more) a paragraph, a
    // Ctrl+click (Cmd+click on a Mac) a sentence; null for a click that places the caret.
    const clickUnit = (event, count) =>
        count === 2
            ? WORD
            : count >= 3
              ? PARAGRAPH
              : !event.shiftKey &&
                  !event.altKey &&
                  (mac ? event.metaKey && !event.ctrlKey : event.ctrlKey && !event.metaKey)
                ? SENTENCE
                : null;
    // A drag's selection reaching the stop `id`, by the unit a multiple press selected.
    const dragStop = (id) => {
        try {
            if (refusedStop(id)) return;
            if (unitSelection?.selection !== nativeSelection) setRange(nativeSelection.anchor, id);
            else if (!extendByUnit(id)) setRange(unitSelection.start, id);
        } catch {
            /* Keep last proved focus. */
        }
    };
    // A drag's selection reaching the point of `event` (its target, clientX and clientY), or the
    // place nearest to it in the text the drag began in. On a page left pending it goes on as a
    // press with Shift there, which waits for that page, its button still `down` or not.
    const dragPoint = ({ target, clientX, clientY, pointerId }, down = true) => {
        try {
            const at = { target, clientX, clientY, pointerId };
            const result = geometry.point(at, nativeSelection.anchor);
            if (result?.caret) dragStop(result.caret.id);
            if (result?.pending === undefined) return;
            dragging = false;
            const keys = { shiftKey: true, altKey: false, ctrlKey: false, metaKey: false };
            const type = down ? 'pointerdown' : 'pointerup';
            pendingPress({ ...at, ...keys, type }, result.pending, 1, down);
        } catch {
            /* Keep last proved focus. */
        }
    };
    const pendingAmong = (first, end) =>
        !!litrynPreviewLifetime.pendingPages?.slice(first, end).some(Boolean);
    // The page under a point of the window, or none.
    const pageAt = (x, y) =>
        document.elementsFromPoint(x, y).find((element) => element.closest?.('svg.page'));
    let takeHeldPress = null,
        takePress = null,
        pendingPress = null,
        menuPress = null;
    if (editable) {
        // A press at a point: the caret there, the unit `count` presses select, or Shift's
        // extension; `drag` lets a held button go on extending it. On a pending page it waits.
        // One made while what was typed before it lands waits for that, and goes then to the same
        // place in the text; so does one the editor carries.
        const pressAt = (event, count, drag = true) => {
            inputTransport?.moved();
            const waits = pendingInput();
            const press =
                (waits || editorHost?.carries(window)) &&
                litrynPress(event, count, pressed(event), drag);
            if (press) editorHost.pending(window, 'move', press);
            if (press || waits) {
                // The press took focus, but the selection has not moved yet. Reporting a
                // selection here would cancel the continuation that just took the press.
                focusSink();
                return;
            }
            if (!editController) pressNow(event, count, drag);
        };
        // `none`: the press was on no text in the paint it was made on, whatever stands there now.
        const pressNow = (event, count, drag, none = false) => {
            const previous = nativeSelection;
            let result;
            try {
                if (none) result = null;
                else if (event.shiftKey && previous)
                    result = geometry.point(event, previous.anchor);
                // The text menu's on the selection leaves it, and what the inspector shows.
                else if (event.menu && onSelection(event)) return;
                else result = inspectPointer(event);
            } catch (error) {
                line('Edit refused', error.message);
                return;
            }
            if (result?.pending !== undefined)
                return pendingPress(event, result.pending, count, drag);
            if (!result?.caret) {
                // A double click in a margin whose page shows no text there holds its caret.
                const at = count === 2 && !event.shiftKey ? pagePoint(event) : null;
                const m = at && pageMargins(at.page);
                const field = !m
                    ? null
                    : at.y <= m.top
                      ? 'header'
                      : at.y >= m.height - m.bottom
                        ? 'footer'
                        : null;
                if (!event.shiftKey) dropCaret();
                if (field) {
                    marginPlace = { page: at.page, field };
                    marginShade();
                    takeKeyboard(true);
                }
                if (result?.refused) textRefused?.(result.refused);
                return;
            }
            pressStop(result.caret.id, event, count, drag);
        };
        // The caret at the stop a press is on, the unit it selects, or the selection it extends; a
        // right click for the text menu on the selection, as the text then stands, leaves it.
        const pressStop = (id, event, count, drag) => {
            const previous = nativeSelection;
            if (event.menu && inSelection(id)) return;
            if (refusedStop(id)) {
                if (!event.shiftKey) dropCaret();
                refuseStop(id);
                return;
            }
            // Header or footer text takes a double click's caret, as in Word; a single click
            // there leaves the caret where it is. Then the person types there.
            const margin = marginOf(id),
                now = marginNow();
            if (margin && (now?.page !== margin.page || now?.field !== margin.field)) {
                if (count === 2 && !event.shiftKey) setRange(id, id);
                return;
            }
            try {
                const unit = clickUnit(event, count);
                const range = unit === null ? null : geometry.unitRange(id, unit);
                if (range && !refusedStop(range.start) && !refusedStop(range.end)) {
                    setRange(range.start, range.end);
                    unitSelection = { unit, ...range, selection: nativeSelection };
                    keepUnit();
                } else if (
                    event.shiftKey &&
                    previous &&
                    unitSelection?.selection === previous &&
                    extendByUnit(id)
                ) {
                    /* Extended by the unit first selected. */
                } else setRange(event.shiftKey && previous ? previous.anchor : id, id);
                dragging = drag;
            } catch (error) {
                line('Edit refused', error.message);
            }
        };
        const pressKeys = (event) => ({
            shiftKey: event.shiftKey,
            altKey: event.altKey,
            ctrlKey: event.ctrlKey,
            metaKey: event.metaKey,
            ...(event.menu ? { menu: true } : {}),
        });
        const holdPress = (event, page, count, drag) => {
            const matrix = litrynCurrentPaint?.pages[page]?.svg.getScreenCTM?.();
            if (!matrix) return;
            const at = new DOMPoint(event.clientX, event.clientY).matrixTransform(
                new DOMMatrix([
                    matrix.a,
                    matrix.b,
                    matrix.c,
                    matrix.d,
                    matrix.e,
                    matrix.f,
                ]).inverse(),
            );
            if (!Number.isFinite(at.x) || !Number.isFinite(at.y)) return;
            litrynHoldPress({
                document: litrynDocumentId(),
                page,
                x: at.x,
                y: at.y,
                count,
                down: drag,
                keys: pressKeys(event),
            });
        };
        // A press on a page still pending waits for it. The editor holds it as a press made while
        // typing (EDITOR_APP "A press that meets pending work"): busy at once, given up by Escape
        // and said after ten seconds, taken at its point once the page is exact. A page shown
        // alone holds it itself.
        pendingPress = (event, page, count, drag) => {
            if (!editorHost) return holdPress(event, page, count, drag);
            const press = litrynPress(event, count, null, drag);
            if (press) editorHost.pending(window, 'move', press);
            focusSink();
        };
        // The held press, taken where its page now stands once that page is exact.
        takeHeldPress = () => {
            const held = litrynHeldPress;
            if (!held || geometry.pagePending(held.page)) return;
            litrynHoldPress(null);
            const svg =
                    held.document === litrynDocumentId() &&
                    litrynCurrentPaint?.pages[held.page]?.svg,
                matrix = svg?.isConnected && svg.getScreenCTM();
            if (!matrix) {
                editorHost?.report?.(
                    window,
                    'The press waited for a page this document no longer has.',
                );
                return;
            }
            const at = new DOMPoint(held.x, held.y).matrixTransform(matrix);
            pressAt(
                { clientX: at.x, clientY: at.y, target: svg, ...held.keys },
                held.count,
                held.down,
            );
        };
        // A press whose turn has come, at its place in the text as it now is, its selection
        // reaching the place its pointer came up at while it waited; false when that text has
        // gone. Still down, the editor carries its drag on (`dragTo`).
        takePress = (move) => {
            const { place, toPlace, gone, page, x, y, count, keys } = move.press;
            if (gone) return false;
            if (place) {
                const id = geometry.places.stopAt(place);
                const waits = id === null || geometry.pagePending(geometry.stop(id).page);
                // A place on a pending page asks for that page; one with no stop yet, the page
                // pressed.
                if (waits) return awaitPages(move, id === null ? page : geometry.stop(id).page);
                pressStop(id, keys, count, false);
            } else {
                const svg = litrynCurrentPaint?.pages[page]?.svg,
                    matrix = svg?.isConnected && svg.getScreenCTM();
                if (!matrix) return false;
                if (geometry.pagePending(page)) return awaitPages(move, page);
                const at = new DOMPoint(x, y).matrixTransform(matrix);
                const event = { clientX: at.x, clientY: at.y, target: svg, ...keys };
                pressNow(event, count, false, place === false);
            }
            const to = toPlace && !keys?.menu ? geometry.places.stopAt(toPlace) : null;
            if (to !== null && to !== undefined && nativeSelection) dragStop(to);
            return true;
        };
        // A right click for the editor's text menu: a press of one click, which leaves the
        // selection it falls on, taken as any press is, at once or in its turn behind what waits.
        menuPress = (event) =>
            pressAt(
                {
                    clientX: event.clientX,
                    clientY: event.clientY,
                    target: event.target,
                    pointerId: event.pointerId,
                    shiftKey: false,
                    altKey: false,
                    ctrlKey: false,
                    metaKey: false,
                    menu: true,
                },
                1,
                false,
            );
        const touch = window.litrynTouchSelection({
            document,
            signal: litrynPreviewLifetime.listeners.signal,
            usable: () => active,
            // A point as a press there: the page under it, never a handle.
            press: (x, y, count) =>
                pressAt(
                    {
                        clientX: x,
                        clientY: y,
                        target:
                            document
                                .elementsFromPoint(x, y)
                                .find((element) => element.closest?.('svg.page')) ?? pane,
                        shiftKey: false,
                        altKey: false,
                        ctrlKey: false,
                        metaKey: false,
                    },
                    count,
                    false,
                ),
            // The selection's end the handle holds moved to the stop nearest the point.
            extend: (fixed, x, y) => {
                const target = document
                    .elementsFromPoint(x, y)
                    .find((element) => element.closest?.('svg.page'));
                if (!target || !nativeSelection || editController) return;
                try {
                    const result = geometry.point({ clientX: x, clientY: y, target }, fixed);
                    if (result?.caret && !refusedStop(result.caret.id))
                        setRange(fixed, result.caret.id);
                } catch {
                    /* Keep the last proved end. */
                }
            },
            selection: () => nativeSelection,
            ends: () => ({
                anchor: root.querySelector('[data-native-edit=anchor]'),
                focus: root.querySelector('[data-native-edit="caret"]'),
            }),
            clipboard: toClipboard,
        });
        touchSelection = touch;
        for (const type of ['resize', 'litryn-view'])
            addEventListener(type, () => touch.update(), {
                signal: litrynPreviewLifetime.listeners.signal,
            });
        listenPane('pointerdown', (event) => {
            if (event.isTrusted && event.button === 0) editorHost?.pointer?.(window);
            if (!active || event.button !== 0) return;
            // No compatible mouse press follows: the field keeps focus and the keyboard.
            event.preventDefault();
            // A newer press replaces one still waiting.
            litrynHoldPress(null);
            if (event.pointerType === 'touch') {
                touch.down(event);
                return;
            }
            touch.hide();
            pressAt(event, litrynPressCount(event, data.revision));
        });
        // A finger held on the page selects; the browser's own menu and text selection do not.
        listenPane('contextmenu', (event) => {
            if (touch.touching()) event.preventDefault();
        });
        document.addEventListener(
            'pointermove',
            (event) => {
                if (!active || !dragging || !nativeSelection || editController) return;
                if (!(event.buttons & 1)) {
                    dragging = false;
                    return;
                }
                dragPoint(event);
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        document.addEventListener(
            'pointerup',
            () => {
                dragging = false;
                if (litrynHeldPress) litrynHeldPress.down = false;
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
        document.addEventListener(
            'pointercancel',
            () => {
                dragging = false;
            },
            { signal: litrynPreviewLifetime.listeners.signal },
        );
    } else listenPane('click', inspectPointer);
    listenPane('keydown', (event) => {
        if (event.key === 'Escape') clear();
    });
    for (const type of ['beforeinput', 'paste', 'cut', 'drop'])
        listenPane(type, (event) => event.preventDefault());
    // Read-only observation seam for repository browser acceptance. No executable
    // native service, mutation command or persistent cross-page token is exported.
    // Read-only capacity facts from this immutable native publication. They
    // grant no edit permission and disappear when the reader is retired.
    const publishingStories = Object.freeze(
        data.stories
            .filter((story) => story.id)
            .map(({ id, overset }) => Object.freeze({ id: decode(id), overset })),
    );
    // The story both ends of the selection stand in, or null.
    const selectedStory = () => {
        if (!nativeSelection || alone) return null;
        const { anchorTarget, focusTarget } = nativeSelection,
            story = data.texts.story(anchorTarget);
        return story && story === data.texts.story(focusTarget) ? decode(story.id) : null;
    };
    performance.mark('litryn-preview-ready');
    return Object.freeze({
        select,
        clear,
        publication: pageToken,
        identity: Object.freeze({
            generation: litrynPreviewLifetime.generation,
            publication: data.publication,
            revision: data.revision,
            evaluation: data.evaluation,
            sourceLength: data.sourceLength,
            sourceId: data.sourceId,
            presentation: 'native',
            resources: data.native.resources || '0',
        }),
        isActive: () => active && (!editorHost || associated()),
        // Its pages left pending (PUBLISHING "Pending pages"): the exact ones before the first
        // pending page, of how many; null when every page is exact.
        pendingPages: () => {
            const pending = litrynPreviewLifetime.pendingPages;
            return pending ? { exact: pending.indexOf(true), pages: pending.length } : null;
        },
        // Its pages as they are drawn and how large (native_geometry.js).
        pageSizes: () => geometry.pageSizes(),
        // Whether a page of [first, end) is left pending.
        pendingAmong,
        // Whether one the person is about to see is: at most `beside` pages from the view, or of
        // [first, end), those the Pages list shows.
        pendingNear: (beside, first = 0, end = 0) => {
            const [top, bottom] = window.litrynViewport();
            const near = !!bottom && pendingAmong(Math.max(0, top - beside), bottom + beside);
            return near || pendingAmong(first, end);
        },
        cancelInput: (token) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            inputTransport?.selectionChanged();
            return true;
        },
        positionInput: (token) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            inputTransport?.position();
            return true;
        },
        focusInput: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection ||
                editController
            )
                return false;
            return focusSink();
        },
        // Where a dragged object in text would go (EDITOR_APP "Objects in text"): the text
        // position under client point (x, y) as a collapsed edit target of this publication, and
        // the drop caret drawn there; the selection stays as it is. Null, the drop caret gone,
        // where no editable text stands there or with no point.
        dropAt: (token, x, y) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return null;
            const none = () => {
                geometry.drop(null);
                return null;
            };
            if (x === null || !data.native.edits) return none();
            const target = document
                .elementsFromPoint(x, y)
                .find((element) => element.closest?.('svg.page'));
            if (!target) return none();
            try {
                const caret = geometry.point({ clientX: x, clientY: y, target })?.caret;
                if (!caret || refusedStop(caret.id)) return none();
                geometry.drop(caret.id);
                const parts = new URL(artifactUrl).pathname.split('/');
                return [
                    parts[3],
                    parts[4],
                    data.revision,
                    data.evaluation,
                    data.publication,
                    data.evaluation,
                    data.native.resources,
                    caret.target,
                    caret.id,
                    caret.id,
                ].map(String);
            } catch {
                return none();
            }
        },
        // A loaded document's caret: its first editable position, which belongs to a real
        // story on a real page, in view. A convention of the editor, with no source effect;
        // with no placed region there is no position and no caret is invented. With `take`
        // false the caret shows and the keyboard stays where it is.
        focusOwner: (token, take = true) => {
            if (token !== pageToken || !active || (editorHost && !associated()) || editController)
                return false;
            if (nativeSelection) {
                if (take) takeKeyboard();
                return true;
            }
            // The caret starts where reading starts: the first page with text.
            const first = geometry.firstInPageOrder();
            if (first === null) return false;
            setRange(first, first, false, take, false);
            revealCaret();
            return true;
        },
        commandSelection: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return null;
            const parts = new URL(artifactUrl).pathname.split('/');
            return [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                nativeSelection.target,
                nativeSelection.anchor,
                nativeSelection.focus,
            ].map(String);
        },
        pressed,
        placeAt: (x, y) => {
            const target = pageAt(x, y);
            return target ? pressed({ clientX: x, clientY: y, target }) : null;
        },
        // A press taken still down, its `pointer` at a point of the window, now `down` or up: the
        // selection follows.
        dragTo: (token, x, y, pointerId, down) => {
            if (token !== pageToken || !active || !nativeSelection || editController) return;
            const target = pageAt(x, y);
            if (target) dragPoint({ clientX: x, clientY: y, target, pointerId }, down);
        },
        // The carried presses still waiting, each at its place in this page's text: one whose text
        // has gone is `gone`. `anywhere`: a command that need not act at the caret came between;
        // while the keyboard is in Source the page shows no caret, but knows the one its edit left.
        carryPresses: (token, presses, anywhere = false) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return;
            const { relocation, relocationFocus, relocationInitial } = data.native;
            const left = relocation && !relocationInitial ? relocation[1] : null;
            const stops = nativeSelection
                ? [nativeSelection.anchor, nativeSelection.focus]
                : left === null
                  ? null
                  : [left, relocationFocus ?? left];
            for (const press of presses) {
                if (press.place) {
                    press.place = geometry.places.follow(press.place, stops, anywhere);
                    press.gone = !press.place;
                }
                if (press.toPlace)
                    press.toPlace = geometry.places.follow(press.toPlace, stops, anywhere);
            }
        },
        // A caret key or press carried while an edit landed, moving the caret this page placed.
        moveCaret: (token, move) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return false;
            if (move?.press) return !!takePress?.(move);
            if (
                !nativeSelection ||
                preferredX === null ||
                !(
                    CARET_ARROWS.includes(move?.key) ||
                    ['Home', 'End', 'PageUp', 'PageDown'].includes(move?.key) ||
                    (move?.key === 'a' && move.unit)
                )
            )
                return false;
            moveCaret({ key: move.key, shift: !!move.shift, unit: !!move.unit });
            return true;
        },
        // A right click on text (the editor's text menu): the caret goes where it was made, as a
        // press puts it, unless it falls on the selection, now or in its turn behind what was
        // typed or pressed before it; false where the page takes no press.
        menuPress: (token, event) => {
            if (token !== pageToken || !active || (editorHost && !associated()) || !menuPress)
                return false;
            menuPress(event);
            return true;
        },
        deletionSelection: (token, forward, count = 1, word = false) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !nativeSelection?.collapsed ||
                editController ||
                inputTransport?.observe().hasIntent ||
                !Number.isSafeInteger(count) ||
                count < 1 ||
                count > 256
            )
                return null;
            let focus = nativeSelection.focus,
                consumed = 0;
            // Coalesce only a bounded run of existing target-local deletion
            // edges. A Paragraph/blank boundary needs a separate fresh commit.
            while (consumed < count) {
                const next = deletionStop(focus, forward, word);
                if (next === null) break;
                // A refused frame's text is not deleted from here, as the page's own key.
                if (refusedStop(next)) {
                    if (!consumed) return null;
                    break;
                }
                focus = next;
                consumed++;
            }
            const target = window.litrynPreview.commandSelection(token);
            if (!target) return null;
            if (consumed) {
                target[8] = String(nativeSelection.focus);
                target[9] = String(focus);
            }
            // The key, with the range to the stop it reached: the session moves that end past a
            // stop inside a grapheme (EDITING "Unicode boundaries").
            return { target, action: forward ? 3 : 2, consumed: consumed || 1 };
        },
        // The page still pending that deletion waits for, or null (deletionWaits).
        deletionWaits: (token, forward, word = false) =>
            token === pageToken && active && !editController ? deletionWaits(forward, word) : null,
        inspectionSelection: (token) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                selected === null
            )
                return null;
            const parts = new URL(artifactUrl).pathname.split('/');
            return [
                parts[3],
                parts[4],
                data.revision,
                data.evaluation,
                data.publication,
                data.evaluation,
                data.native.resources,
                selected,
                0,
                0,
            ].map(String);
        },
        // Find's matches on the page, each [anchor, focus] stops of one story's text, painted
        // under the selection; an empty list clears them.
        findHighlights: (token, ranges) => {
            if (token !== pageToken || !active || !Array.isArray(ranges) || ranges.length > 10000)
                return;
            const stops = ranges.map(([anchor, focus]) => [Number(anchor), Number(focus)]);
            if (stops.every((pair) => pair.every(Number.isSafeInteger))) geometry.findRanges(stops);
        },
        // The view has moved (native_viewport.js): the pages it came near show what is selected,
        // found, inspected and marked on them.
        drawNear: () => geometry.drawNear(),
        revealSelection: (token, target, anchor, focus, take = true) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent
            )
                return false;
            try {
                target = Number(target);
                anchor = Number(anchor);
                focus = Number(focus);
                if (
                    ![target, anchor, focus].every(Number.isSafeInteger) ||
                    geometry.stop(anchor).target !== target
                )
                    return false;
                const took = setRange(anchor, focus, false, take, false);
                inputTransport?.moved();
                revealCaret();
                if (took) focusOnce();
                return true;
            } catch {
                return false;
            }
        },
        // Draws the problem marks, the stand-ins' and `boxes`, the marks of problems no text
        // stands in for. While the person types (`typing`), a mark touching the page's caret, or
        // the source caret's byte offset `sourceCaret()` gives, is held until typing rests or the
        // caret leaves it; the others show at once.
        problemMarks: (token, typing = false, sourceCaret = () => null, boxes = []) => {
            if (token !== pageToken || !active) return;
            markRequest = { typing, sourceCaret, boxes: Array.isArray(boxes) ? boxes : [] };
            drawMarks();
        },
        adopted: (token, activate = true, restore = true, follow = activate) => {
            if (token !== pageToken || !active || (editorHost && !associated())) return false;
            const shown = litrynShownCaret;
            const sameDocument = shown && shown.document === litrynDocumentId();
            // A blank story offers a starting point even on a settings edit. A person who
            // put the caret away still has none. A real edit or history relocation stands.
            let kept = sameDocument && shown.places === null && data.native.relocationInitial;
            if (restore && editable && sameDocument && shown.revision === data.revision)
                try {
                    const [anchor, focus] = shown.places?.map(geometry.stopAt) ?? [null, null];
                    kept = !shown.places;
                    if (anchor !== null && focus !== null) {
                        setRange(anchor, focus, false, activate, false);
                        preferredX = litrynShownCaret.column = shown.column;
                        litrynShownCaret.brought = shown.brought;
                        kept = true;
                        keptUnit(shown.unit);
                        if (shown.reveal) revealCaret();
                    }
                } catch {}
            if (!kept && restore && editable && data.native.relocation) {
                const [target, stop] = data.native.relocation;
                try {
                    if (geometry.stop(stop).target !== target)
                        throw Error('Relocation target mismatch');
                    setRange(stop, data.native.relocationFocus ?? stop, false, activate, false);
                    litrynShownCaret.brought = true;
                    // The edit's caret, typed on this page, and Undo and Redo's, which may stand
                    // anywhere: the view follows it. An edit made elsewhere leaves it be.
                    // Keys may still be queued. Follow each landing without taking focus again.
                    if (data.native.relocationReveal || follow) revealCaret();
                    performance.mark('litryn-caret-placed');
                } catch (error) {
                    editClear();
                    line('Relocation refused', error.message);
                }
            }
            takeHeldPress?.();
            pane.dataset.inputFocused = String(
                document.hasFocus() && document.activeElement === inputSink,
            );
            litrynView.placed();
            return true;
        },
        retire: (token, keepPaint = false) => {
            if (token !== pageToken) return false;
            keepPaint = !!editorHost && keepPaint === true;
            if (!active) {
                if (!keepPaint) geometry.editClear();
                return true;
            }
            editClear(keepPaint);
            clearInspection();
            geometry.retire(keepPaint);
            active = false;
            asked = held = null;
            litrynPreviewLifetime.listeners.abort();
            editController?.abort();
            // The window's one input field is not this publication's: it is never disabled.
            root.querySelectorAll('button,textarea,input').forEach((b) => {
                if (b !== inputSink) b.disabled = true;
            });
            return true;
        },
        publishing: () => (active && associated() ? publishingStories : null),
        planReuse: () => data.planReuse?.slice() || null,
        storage: () => ({
            active,
            // What this preview holds: the text and source only once something asked for them.
            sourceBytes: held ? held.source.length : 0,
            textBytes: held ? held.stories.reduce((n, { text }) => n + text.length, 0) : 0,
            native: geometry.storage(),
        }),
        // Each frame's text state, which the parent reads from the current graph. A caret drawn
        // before it arrived is placed now, or retired if its frame is refused.
        // Whether keys that need this page's stops can be taken now (framesPending).
        inputReady: (token) => token === pageToken && active && !framesPending(),
        // `frames` null: the parent has no map for this publication (its graph refused or
        // failed), so none is awaited and its transformed frames stay refused.
        setFrameMap: (token, frames, refused) => {
            if (token !== pageToken || !active) return;
            textRefused = refused;
            const pending = framesPending();
            if (frames === null) {
                framesSettled = true;
                if (pending) editorHost?.ready(window);
                return;
            }
            // Each caret moved gives the same list again, each graph read another.
            if (frames === framesGiven) return;
            framesGiven = frames;
            const { key, placed } = litrynFrameList(frames);
            if (key === frameList) return;
            frameList = key;
            const stories = new Map(data.stories.map((story) => [decode(story.id), story]));
            geometry.setFrames(
                placed.map((frame) => {
                    const story = stories.get(frame.story);
                    return {
                        ...frame,
                        firstTarget: story?.firstTarget ?? -1,
                        targetCount: story?.targetCount ?? 0,
                    };
                }),
            );
            if (markRequest) drawMarks();
            // The caret or range is painted in its frame now, and stays the same selection: a
            // word the keyboard is composing at it goes on (its input holds while the selection
            // does).
            if (nativeSelection && !editController)
                try {
                    geometry.editRange(nativeSelection.anchor, nativeSelection.focus);
                    if (litrynShownCaret.reveal) revealCaret();
                } catch {
                    const focus = nativeSelection.focus;
                    editClear();
                    refuseStop(focus);
                }
            if (pending) editorHost?.ready(window);
        },
        focusStory: (token, id, frame = null) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent ||
                alone
            )
                return false;
            const story = data.stories.find((story) => decode(story.id) === id);
            if (!story) return false;
            try {
                // That frame's first position when it has one, else the story's first it can draw.
                const stop =
                    (frame === null
                        ? null
                        : geometry.firstEditable(
                              story.firstTarget,
                              story.targetCount,
                              (s) => geometry.frameOfStop(s)?.id === frame,
                          )) ??
                    geometry.firstEditable(
                        story.firstTarget,
                        story.targetCount,
                        (s) => !refusedStop(s.id),
                    );
                if (stop === null || refusedStop(stop)) return false;
                setRange(stop, stop, false, true, false);
                return true;
            } catch {
                return false;
            }
        },
        // Insert › Header or Footer (EDITING "Headers and footers on the page"): the caret at the
        // start of that text on page `page`, or held in its margin where the page shows none.
        marginAt: (token, page, field) => {
            if (
                token !== pageToken ||
                !active ||
                (editorHost && !associated()) ||
                !editable ||
                editController ||
                inputTransport?.observe().hasIntent ||
                !Number.isSafeInteger(page) ||
                !litrynCurrentPaint?.pages[page] ||
                !['header', 'footer'].includes(field)
            )
                return false;
            try {
                const stop = geometry.firstEditable(
                    0,
                    data.texts.targets,
                    (s) => s.page === page && data.texts.story(s.target)?.margin === field,
                );
                if (stop !== null) {
                    if (refusedStop(stop)) return false;
                    setRange(stop, stop, false, true, false);
                    return true;
                }
                dropCaret();
                if (!pageMargins(page)) return false;
                marginPlace = { page, field };
                marginShade();
                takeKeyboard();
                return true;
            } catch {
                return false;
            }
        },
        // Layers hid the caret's frame: this workspace retires it. No source effect.
        clearSelection: () => {
            if (active && !editController) dropCaret();
        },
        selectionState: () => ({
            framesKnown: frameList !== null,
            nativeSelection,
            // Where its ends stand in the text, the same in any publication of that text; the
            // stops themselves are numbered over this publication's exact pages.
            places: nativeSelection
                ? [
                      geometry.stopPlace(nativeSelection.anchor),
                      geometry.stopPlace(nativeSelection.focus),
                  ]
                : null,
            brought: !!nativeSelection && !!litrynShownCaret?.brought,
            story: selectedStory(),
            focusPage: nativeSelection ? geometry.stop(nativeSelection.focus).page : null,
            pages: geometry.pageCount,
        }),
        // The pages the selection starts and ends on, counted from one; 0 for none.
        selectionPages: () =>
            nativeSelection
                ? [nativeSelection.anchor, nativeSelection.focus].map(
                      (id) => geometry.stop(id).page + 1,
                  )
                : [0, 0],
        dragging: () => dragging,
        writing: () => (active && associated() ? data.native.writing || null : null),
        observe: () => ({
            planReuse: data.planReuse,
            active,
            selected,
            inspections,
            nativeSelection,
            focusPage: nativeSelection ? geometry.stop(nativeSelection.focus).page : null,
            input: inputTransport?.observe(),
            preferredX: preferredX === null ? null : String(preferredX),
            native: geometry.observe(),
            // Asked for where they are read (inspectionData), so an observer that only prints or
            // copies what it observes asks for nothing.
            paragraphs: async () => paragraphTexts(await inspectionData()),
            components: geometry.componentCount,
        }),
    });
};
// The editor's frame loads its shell, no page in it, and its installer paints each publication
// (OUTPUT "Browser and live lifecycle"); a publication page read whole builds its own.
window.litrynPreviewReady =
    document.documentElement.dataset.litrynShell === 'true'
        ? Promise.resolve()
        : litrynBuildPreview(document, location.href, litrynPreviewLifetime).then((preview) => {
              if (preview) window.litrynPreview = preview;
          });
// Attach the failure observer before iframe load. Keep the original promise
// rejected for the adopting host; early failures must never become an active
// frame or an unhandled rejection while that host waits for load.
window.litrynPreviewReady.catch((error) => {
    window.litrynPreviewLifecycle.retire();
    const inspector = document.getElementById('inspector');
    if (inspector)
        inspector.textContent = 'Native preview unavailable: ' + String(error).slice(0, 512);
});

// One immutable current paint key and at most one candidate. The app still owns
// URL/revision adoption and source queues; this shell owns only presentation.
let litrynCurrentPaint = null,
    litrynStaging = null,
    litrynInstalledRoot = null,
    // Sections paint defines each file's picture once, before the pages, and places it by a
    // <use> of its id (PUBLISHING "Update transport"). The definitions stand here, outside
    // the pages, and one a publication still has keeps its element, so it is not decoded again.
    litrynPictures = null;
// A picture's definition exactly as text_svg.c writes it, or none.
const litrynPicture =
    /<svg width="0" height="0" aria-hidden="true"><defs><symbol id="(litryn-image-[0-9a-f]{64})" viewBox="0 0 [1-9][0-9]{0,9} [1-9][0-9]{0,9}" preserveAspectRatio="none"><image width="[1-9][0-9]{0,9}" height="[1-9][0-9]{0,9}" style="image-orientation:none" preserveAspectRatio="none" href="data:image\/(?:png|jpeg);base64,[A-Za-z0-9+/]*={0,2}"\/><\/symbol><\/defs><\/svg>/g;
// A section tag's attributes, as the HTML parser reads them, for a kept page whose section is not
// parsed again: only name="value" pairs with no character reference; anything else is parsed.
const litrynSectionTag = (before) => {
    const end = before.indexOf('>');
    if (!before.startsWith('<section ') || end < 0) return null;
    const attributes = new Map(),
        rest = before
            .slice(8, end)
            .replace(/ ([a-z][a-z0-9-]*)="([^"&<>]*)"/g, (_, name, value) => {
                if (attributes.has(name)) return '!';
                attributes.set(name, value);
                return '';
            });
    return rest ? null : attributes;
};
// The attributes of a page that waits for its own paint: its tag's and the mark. One map for one
// tag, as the section it was written to is not read again.
const litrynWaiting = new WeakMap();
const litrynWaitingTag = (tag) => {
    if (!litrynWaiting.has(tag)) litrynWaiting.set(tag, new Map(tag).set('data-pending', ''));
    return litrynWaiting.get(tag);
};
const litrynInstallWork = {
    begun: 0,
    committed: 0,
    cancelled: 0,
    reusedPages: 0,
    parsedPages: 0,
};
const litrynPublicationLifetime = (lifetime, preview) =>
    Object.freeze({
        retire: () => {
            lifetime.retired = true;
            lifetime.listeners.abort();
            preview.retire(preview.publication);
            lifetime.geometry?.release();
            lifetime.geometry = null;
            lifetime.adoptRoot = null;
        },
    });
window.litrynPreviewInstallation = Object.freeze({
    version: 1,
    visualMetadata: 1,
    sections: 1,
    observe: () => ({
        ...litrynInstallWork,
        retainedPaintCodeUnits:
            litrynCurrentPaint?.pages.reduce((n, p) => n + p.prepared.paint.length, 0) || 0,
        diagnosticDraws: litrynCurrentPaint?.pages.reduce((n, p) => n + p.draws.length, 0) || 0,
        staging: litrynStaging ? 1 : 0,
        stagedHeapBytes: litrynStaging?.storage() || 0,
        keyCodeUnits: litrynCurrentPaint
            ? litrynCurrentPaint.pages.reduce(
                  (n, page) => n + page.visual.keyCodeUnits + page.after.length,
                  0,
              ) + [...litrynCurrentPaint.resources.values()].reduce((n, path) => n + path.length, 0)
            : 0,
    }),
    // Whether a page shows the publication's glyphs over a rectangle (client coordinates, as the
    // caret's): its paint is that publication's, installed, and each glyph run shown there drawn.
    // The typing endpoint ends only in a frame where the caret's page and rectangle answer true,
    // so the caret is never counted ahead of the character it follows.
    painted: (publication, page, at) =>
        !!window.litrynPreview?.isActive() &&
        window.litrynPreview.publication === publication &&
        litrynCurrentPaint?.publication === publication &&
        !!litrynCurrentPaint.pages[page] &&
        !!at &&
        window.litrynGlyphDrawnAt(litrynCurrentPaint.pages[page].layers, at),
    diagnostic: (publication, page, index) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !Number.isSafeInteger(page) ||
            !Number.isSafeInteger(index) ||
            page < 0 ||
            index < 0
        )
            return null;
        const draw = litrynCurrentPaint?.pages[page]?.draws[index];
        // Its matrix too: a glyph on a path is turned.
        return draw
            ? { outline: draw.id, fields: draw.fields.slice(), matrix: draw.matrix.slice() }
            : null;
    },
    // The page's `paint:glyphs:rules` runs, one per frame painting there, in paint order. Read
    // from the section as installed for this publication: a retained section keeps older bytes.
    frameRuns: (publication, page) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page]
        )
            return null;
        const runs = / data-frames="([0-9: ]+)"/.exec(litrynCurrentPaint.pages[page].before);
        return runs
            ? runs[1].split(' ').map((run) => {
                  const [paint, glyphs, rules] = run.split(':').map(Number);
                  return { paint, glyphs, rules };
              })
            : [];
    },
    // The page's `paint:source` pairs: each source a frame's own layer paints there (its box's
    // fill and stroke, its column rules, its paragraph boxes) with that frame's paint position,
    // read as frameRuns reads its runs.
    framePaints: (publication, page) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page]
        )
            return null;
        const pairs = / data-frame-paints="([0-9: ]+)"/.exec(litrynCurrentPaint.pages[page].before);
        return pairs
            ? pairs[1].split(' ').map((pair) => {
                  const [paint, source] = pair.split(':').map(Number);
                  return { paint, source };
              })
            : [];
    },
    // The glyphs painted now, in page and paint order, Layers' hidden ones left out: each one's
    // page, draw index, outline name, glyph matrix, ink box in page inches and text-stroke (its
    // width in page inches, colour and join, or null) and gradient (its form, geometry in page
    // inches and stops, or null). For tests and tools that read the canvas
    // paint as they would read glyph nodes; never edit authority.
    glyphs: (publication) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint
        )
            return null;
        return litrynCurrentPaint.pages.flatMap((page, p) =>
            page.layers.flatMap((layer) =>
                layer.paints.flatMap((paint, i) =>
                    layer.hidden?.has(layer.first + i)
                        ? []
                        : [
                              {
                                  page: p,
                                  index: layer.first + i,
                                  outline: page.draws[layer.first + i].id,
                                  matrix: paint.matrix.slice(),
                                  ink: paint.ink && paint.ink.slice(),
                                  stroke: paint.stroke && { ...paint.stroke },
                                  gradient: paint.gradient && {
                                      radial: paint.gradient.radial,
                                      geometry: paint.gradient.geometry.slice(),
                                      stops: paint.gradient.stops.map((stop) => stop.slice()),
                                  },
                              },
                          ],
                ),
            ),
        );
    },
    // The outline path data a producer name denotes in the current publication.
    outline: (publication, id) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            typeof id !== 'string'
        )
            return null;
        const path = litrynCurrentPaint?.resources.get(id);
        return path === undefined ? null : path.slice(path.indexOf(' d="') + 4, -3);
    },
    // Presentation-only hiding (Layers): these draws of the page are not painted.
    hideGlyphs: (publication, page, indices) => {
        if (
            !window.litrynPreview?.isActive() ||
            window.litrynPreview.publication !== publication ||
            !litrynCurrentPaint?.pages[page] ||
            !Array.isArray(indices)
        )
            return false;
        window.litrynGlyphHide(litrynCurrentPaint.pages[page].layers, new Set(indices));
        return true;
    },
    cancel: () => {
        litrynStaging?.cancel();
    },
    stage: async (html, artifactUrl, expected) => {
        if (!document.documentElement.dataset.litrynEditor || window.parent === window)
            throw Error('Editor shell required');
        if (litrynStaging) throw Error('Publication staging already occupied');
        expected = Object.freeze({
            document: expected.document,
            revision: expected.revision,
            publication: expected.publication,
            ...(expected.generation === undefined ? {} : { generation: expected.generation }),
        });
        if (
            !Object.values(expected).every(
                (id) => typeof id === 'string' && /^[0-9]{1,20}$/.test(id),
            )
        )
            throw Error('Invalid publication identity');
        const url = new URL(artifactUrl, location.href);
        if (
            url.origin !== location.origin ||
            url.pathname.split('/')[3] !== expected.document ||
            (expected.generation !== undefined &&
                url.pathname.split('/')[4] !== expected.generation) ||
            !/^\/[^/]+\/artifact\/\d+\/\d+\/index\.html$/.test(url.pathname)
        )
            throw Error('Invalid publication capability');
        if (
            typeof html !== 'string' &&
            (!html ||
                html.version !== 1 ||
                (!Array.isArray(html.bodyUnits) && typeof html.body !== 'string') ||
                (typeof html.snapshot !== 'string' && !Array.isArray(html.snapshotParts)) ||
                !Number.isSafeInteger(html.completeBytes) ||
                html.completeBytes > Number.MAX_SAFE_INTEGER)
        )
            throw Error('Publication sections refused');
        performance.clearMarks();
        performance.mark('litryn-install-start');
        const publication = typeof html === 'string' ? window.litrynPublicationBody(html) : html;
        // The body as its units where they have the producer's layout: an unchanged page is then
        // known by its unit's key, and the whole body is never joined or scanned. Else read whole.
        const units = window.litrynPaintUnits(publication.bodyUnits);
        let head, tail, parts;
        if (units) ({ head, tail } = parts = units);
        else {
            const body = publication.body;
            const begin = body.indexOf('<article id="document"'),
                content = body.indexOf('>', begin) + 1,
                end = body.indexOf('</article>', content);
            if (begin < 0 || !content || end < content) throw Error('Native document missing');
            parts = window.litrynPaintParts(body.slice(content, end));
            head = body.slice(0, content);
            tail = body.slice(end);
        }
        const previous = litrynCurrentPaint;
        // Definitions in the unit the installed ones were: the same outlines and pictures.
        const sameDefinitions =
            !!parts.definitionsKey && parts.definitionsKey === previous?.definitionsKey;
        const nativeResources = sameDefinitions
            ? previous.resources
            : window.litrynPaintResources(parts.definitions);
        // Each picture's element: the installed one where it stands already, else parsed now.
        const pictures = sameDefinitions ? new Map(previous.pictures) : new Map();
        for (const [markup, id] of sameDefinitions
            ? []
            : parts.definitions.matchAll(litrynPicture)) {
            if (pictures.has(id)) throw Error('Duplicate native picture');
            const installed = previous?.pictures?.get(id);
            if (installed) pictures.set(id, installed);
            else {
                const parsed = new DOMParser().parseFromString(markup, 'text/html').body;
                if (parsed.childElementCount !== 1) throw Error('Invalid native picture');
                pictures.set(id, parsed.firstElementChild);
            }
        }
        if (!sameDefinitions && parts.definitions.includes('litryn-image-') && !pictures.size)
            throw Error('Unknown native picture structure');
        performance.mark('litryn-install-sections');
        const snapshotData =
            typeof html !== 'string' && html.snapshotParts
                ? window.litrynSnapshotParts(html.snapshotParts)
                : JSON.parse(publication.snapshot);
        if (typeof html !== 'string') {
            // The packet as its units' views (the reader keys each by its digest), or in one view
            // when the units carried none.
            const units = html.packetUnits;
            if (
                snapshotData.native?.packet !== null ||
                snapshotData.native.packetEncoding !== 'base64-v1' ||
                !Number.isSafeInteger(html.packetLength) ||
                (!units &&
                    (!ArrayBuffer.isView(html.packet) ||
                        html.packet.BYTES_PER_ELEMENT !== 1 ||
                        html.packet.length !== html.packetLength))
            )
                throw Error('Native packet section mismatch');
            snapshotData.native.packetEncoding = 'bytes-v1';
            snapshotData.native.packet = units ? window.litrynDecodedPages(html) : html.packet;
        }
        const resourceIdentity = snapshotData.native?.resources;
        const sameResources = !!previous && resourceIdentity === previous.resourceIdentity;
        // Each page's state, from the page table (PUBLISHING "Update transport"); a
        // publication read whole has none, and every page of it is exact. A pending page shows
        // the shown publication's page as it stands (its section, svg, paint and the tag it was
        // given), marked; one with no last paint, or that the shown publication lacks, drew
        // under other outlines or was loaded whole with (no page installed in place to keep),
        // shows what this publication carries for it, marked alike.
        const states = typeof html === 'string' ? null : html.pages?.states;
        if (states && states.length !== parts.pages.length)
            throw Error('Native page table mismatch');
        const pending = parts.pages.map((_, i) => !!states && !(states[i] & 1));
        // Each kept page's record in the shown reader and its section tag's attributes.
        const records = [],
            tags = [];
        const shownPending = pending.map((wait, i) => {
            // A page that has no last paint (state bit 2) is another document's as shown.
            if (!wait || states[i] & 4 || !sameResources || !previous.pages[i]) return false;
            tags[i] = previous.pages[i].tag ?? litrynSectionTag(previous.pages[i].before);
            records[i] = tags[i] && previous.geometry?.pageRecord(i);
            return !!records[i];
        });
        // A pending page keeps the paint that was actually shown, including its
        // own outline dependencies, until a publication makes the page exact.
        const preparedPaint = parts.pages.map((page, i) =>
            shownPending[i]
                ? previous.pages[i].prepared
                : window.litrynPrepareVisualPaint(
                      page,
                      nativeResources,
                      sameResources ? previous.pages[i]?.prepared : null,
                      parts.definitionsKey,
                  ),
        );
        const visual = preparedPaint.map((page) => page.visual);
        // Whole pages kept as they are; and kept pages whose glyph runs changed, whose layers
        // repaint only what changed. A kept page keeps its section, svg and overlays as they
        // stand (its record in the shown reader), its section tag's attributes read from its
        // text, so nothing of it is parsed or built again. Anything else is parsed and drawn again.
        const kept = parts.pages.map(
            (page, i) =>
                shownPending[i] ||
                (sameResources &&
                    page.after === previous.pages[i]?.after &&
                    visual[i].skeleton === previous.pages[i].visual.skeleton &&
                    visual[i].viewport === previous.pages[i].visual.viewport &&
                    !!(records[i] = previous.geometry?.pageRecord(i)) &&
                    !!(tags[i] =
                        page.before === previous.pages[i].before && previous.pages[i].tag
                            ? previous.pages[i].tag
                            : litrynSectionTag(page.before))),
        );
        // A page whose prepared paint is the previous one's (the same paint bytes, and every
        // outline it draws the same path) is equal as it stands: only the others are compared.
        const reuse = kept.map(
            (keep, i) =>
                keep &&
                (preparedPaint[i] === previous.pages[i].prepared ||
                    window.litrynVisualEqual(
                        visual[i],
                        previous.pages[i].visual,
                        nativeResources,
                        previous.resources,
                    )),
        );
        performance.mark('litryn-install-keys');
        const outlineOf = (id) => {
            const path = nativeResources.get(id);
            return path === undefined ? undefined : path.slice(path.indexOf(' d="') + 4, -3);
        };
        const paint = parts.pages
            .map((page, i) => (kept[i] ? '' : page.before + visual[i].skeleton + page.after))
            .join('');
        const parsed = new DOMParser().parseFromString(head + paint + tail, 'text/html');
        const root = document.createElement('div');
        root.append(...parsed.body.childNodes);
        // A pending page drawn from what this publication carries is marked as a retained one is.
        if (pending.some((wait, i) => wait && !kept[i])) {
            const sections = [...root.querySelectorAll('#document section[data-page]')];
            pending.forEach((wait, i) => {
                const section = kept[i] ? null : sections.shift();
                if (wait && section) section.setAttribute('data-pending', '');
            });
        }
        const snapshot = document.createElement('script');
        snapshot.type = 'application/json';
        snapshot.id = 'snapshot';
        // The node names the publication; the preview holds its snapshot.
        snapshot.textContent = JSON.stringify({
            version: snapshotData.version,
            publication: snapshotData.publication,
            revision: snapshotData.revision,
            evaluation: snapshotData.evaluation,
            sourceId: snapshotData.sourceId,
            sourceLength: snapshotData.sourceLength,
            complete: false,
        });
        root.append(snapshot);
        performance.mark('litryn-install-html');
        const lifetime = {
            retired: false,
            geometry: null,
            listeners: new AbortController(),
            retained: kept.some(Boolean)
                ? kept.map((keep, i) =>
                      keep
                          ? {
                                record: records[i],
                                attributes: pending[i] ? litrynWaitingTag(tags[i]) : tags[i],
                            }
                          : null,
                  )
                : null,
            pendingPages: pending.some(Boolean) ? pending : null,
        };
        let preview = null,
            committed = false;
        const cancel = () => {
            if (committed || lifetime.retired) return;
            lifetime.retired = true;
            litrynInstallWork.cancelled++;
            lifetime.listeners.abort();
            preview?.retire(preview.publication);
            lifetime.geometry?.release();
            lifetime.geometry = null;
            lifetime.adoptRoot = null;
            if (litrynStaging === candidate) litrynStaging = null;
        };
        const candidate = {
            cancel,
            storage: () => lifetime.geometry?.storage().wasmHeapBytes || 0,
        };
        litrynStaging = candidate;
        litrynInstallWork.begun++;
        try {
            preview = await litrynBuildPreview(root, url.href, lifetime, snapshotData);
            if (lifetime.retired || litrynStaging !== candidate) {
                cancel();
                return null;
            }
            if (
                !preview ||
                preview.identity.revision !== expected.revision ||
                preview.identity.publication !== expected.publication
            )
                throw Error('Candidate publication association mismatch');
            // The candidate's svg for each page parsed; a kept page has none.
            const parsedSvgs = [...root.querySelectorAll('#document svg.page')];
            if (parsedSvgs.length !== kept.filter((keep) => !keep).length)
                throw Error('Candidate paint cardinality mismatch');
            const svgs = kept.map((keep) => (keep ? null : parsedSvgs.shift()));
            // A new page's paint, its runs as glyph layers, grouped in its svg. A kept page keeps
            // its group and layers; its changed runs plan a repaint.
            const layers = [],
                plans = [];
            const groups = svgs.map((svg, i) => {
                if (kept[i]) {
                    layers[i] = previous.pages[i].layers;
                    if (!reuse[i])
                        plans[i] = visual[i].runs.map((run, k) =>
                            window.litrynGlyphPlan(
                                layers[i][k],
                                previous.pages[i].visual.runs[k],
                                run,
                                outlineOf,
                            ),
                        );
                    return previous.pages[i].group;
                }
                layers[i] = window.litrynGlyphCanvas(svg, visual[i].runs, outlineOf);
                const group = document.createElementNS('http://www.w3.org/2000/svg', 'g');
                for (const node of [...svg.children])
                    if (
                        node.matches(
                            'foreignObject[data-glyphs], rect.paper, path[data-graphic], path[data-rule], svg[data-image], g[data-scope], clipPath, mask, filter, defs',
                        )
                    )
                        group.append(node);
                return group;
            });
            const ui = ['header', 'aside', '#snapshot'].map((selector) => {
                const next = root.querySelector(selector),
                    current = litrynInstalledRoot?.querySelector(selector);
                if (!next || (litrynInstalledRoot && !current))
                    throw Error('Incomplete native presentation shell');
                return { next, current };
            });
            const stats = {
                reusedKeys: preparedPaint.filter((page, i) => page === previous?.pages[i]?.prepared)
                    .length,
                pages: parts.pages.length,
                pendingPages: pending.filter(Boolean).length,
                reusedPages: reuse.filter(Boolean).length,
                parsedPages: reuse.filter((x) => !x).length,
                retainedRoots: kept.filter(Boolean).length,
                reusedDraws: visual.reduce(
                    (n, page, i) =>
                        n +
                        (reuse[i]
                            ? page.draws.length
                            : plans[i]
                              ? plans[i].reduce((m, plan) => m + plan.kept, 0)
                              : 0),
                    0,
                ),
            };
            return Object.freeze({
                preview,
                stats,
                cancel,
                commit: () => {
                    if (
                        committed ||
                        lifetime.retired ||
                        litrynStaging !== candidate ||
                        litrynCurrentPaint !== previous
                    )
                        throw Error('Stale publication candidate');
                    // No await beyond this point: fresh validated geometry, paint and
                    // input callbacks become current in the same JavaScript task.
                    window.litrynPreviewLifecycle.retire();
                    // Changed runs of kept pages repaint only what changed.
                    plans.forEach((page) => {
                        let first = 0;
                        for (const plan of page || []) {
                            window.litrynGlyphApply(plan, first);
                            first += plan.paints.length;
                        }
                    });
                    svgs.forEach((svg, i) => {
                        if (svg) svg.prepend(groups[i]);
                    });
                    // Replaced pages' layers are released; a new page replacing one near the
                    // viewport draws at once, the others when they come near.
                    const currentPane = litrynInstalledRoot?.querySelector('#document'),
                        oldSections = currentPane ? currentPane.children : [];
                    const shown = svgs.map((svg, i) => !!svg && window.litrynGlyphShown(i));
                    previous?.pages.forEach((page, i) => {
                        if (!kept[i]) window.litrynGlyphRetire(page.layers);
                    });
                    // A kept page's section, svg and overlays stay as they are, given the
                    // attributes that differ; only parsed pages' sections move in.
                    if (lifetime.retained) lifetime.geometry.bindRetained();
                    if (litrynInstalledRoot) {
                        const replaced = svgs.flatMap((svg, i) =>
                            svg ? [[i, svg.closest('section[data-page]')]] : [],
                        );
                        const old = [...replaced].map(([i]) => oldSections[i]);
                        replaced.forEach(([, section], k) => {
                            if (old[k]) old[k].replaceWith(section);
                            else currentPane.append(section);
                        });
                        while (oldSections.length > parts.pages.length)
                            oldSections[parts.pages.length].remove();
                        // Keep the article and unchanged pages in place. Only the
                        // candidate's source/diagnostic UI and input sink move in.
                        for (const { next, current } of ui) current.replaceWith(next);
                        for (const child of [...litrynInstalledRoot.children])
                            if (!child.matches('header,main,#snapshot')) child.remove();
                        for (const child of [...root.children])
                            if (!child.matches('header,main,#snapshot'))
                                litrynInstalledRoot.append(child);
                        lifetime.adoptRoot(litrynInstalledRoot, currentPane);
                    } else {
                        for (const child of [...document.body.childNodes]) child.remove();
                        document.body.append(root);
                        litrynInstalledRoot = root;
                    }
                    svgs.forEach((svg, i) => {
                        if (svg) window.litrynGlyphAdopt(layers[i], shown[i]);
                    });
                    // Pictures no page uses now leave; new ones come in; kept ones stay put.
                    if (pictures.size && !litrynPictures?.isConnected) {
                        litrynPictures = document.createElement('div');
                        litrynPictures.id = 'litryn-pictures';
                        litrynPictures.setAttribute('aria-hidden', 'true');
                        litrynPictures.style.cssText =
                            'position:absolute;width:0;height:0;overflow:hidden';
                        document.body.append(litrynPictures);
                    }
                    if (litrynPictures) {
                        const wanted = new Set(pictures.values());
                        for (const node of [...litrynPictures.children])
                            if (!wanted.has(node)) node.remove();
                        for (const node of wanted)
                            if (node.parentNode !== litrynPictures) litrynPictures.append(node);
                    }
                    if (litrynDocumentId(url) !== litrynDocumentId())
                        history.replaceState(null, '', url.href);
                    litrynViewportChanged();
                    litrynCurrentPaint = {
                        publication: preview.publication,
                        resources: nativeResources,
                        pictures,
                        resourceIdentity,
                        definitionsKey: parts.definitionsKey ?? null,
                        geometry: lifetime.geometry,
                        pages: parts.pages.map((carried, i) => {
                            // A pending page shown as it stood is the shown page still.
                            const page = shownPending[i] ? previous.pages[i] : carried;
                            return {
                                prepared: preparedPaint[i],
                                before: page.before,
                                // The tag's attributes as read from `before`, for a kept page.
                                tag: tags[i] ?? null,
                                after: page.after,
                                draws: visual[i].draws,
                                group: groups[i],
                                layers: layers[i],
                                svg: svgs[i] || previous.pages[i].svg,
                                visual: visual[i],
                            };
                        }),
                    };
                    window.litrynPreview = preview;
                    window.litrynPreviewLifecycle = litrynPublicationLifetime(lifetime, preview);
                    performance.mark('litryn-install-adopted');
                    committed = true;
                    litrynStaging = null;
                    litrynInstallWork.committed++;
                    litrynInstallWork.reusedPages += stats.reusedPages;
                    litrynInstallWork.parsedPages += stats.parsedPages;
                    return stats;
                },
            });
        } catch (error) {
            cancel();
            throw error;
        }
    },
});
// The paint `page` holds of that publication, for its thumbnail in the editor's Pages list; null
// while it holds none of it. Presentation only: never edit authority.
const litrynPagePaint = (publication, page) =>
    window.litrynPreview?.isActive() &&
    window.litrynPreview.publication === publication &&
    litrynCurrentPaint?.publication === publication
        ? (litrynCurrentPaint.pages[page] ?? null)
        : null;
// What of the page is no text: its markup, in which a run of glyphs holds none, and the
// definitions of the pictures it places, by their names.
window.litrynPageShapes = (publication, page) => {
    const paint = litrynPagePaint(publication, page);
    return paint && { markup: paint.visual.skeleton, pictures: litrynCurrentPaint.pictures };
};
// Its text lines: one entry per run of glyphs on one baseline, [start, end, baseline, height,
// colour] in page inches, height its tallest glyph's ink (a heading's is taller than its text's)
// and colour its first glyph's. A run ends at a gap wider than that (a column's gutter, a table's
// cell). O(the page), and the same list while the page's paint is the same.
const litrynLinesOf = new WeakMap();
window.litrynPageLines = (publication, page) => {
    const paint = litrynPagePaint(publication, page);
    if (!paint) return null;
    const known = litrynLinesOf.get(paint.prepared);
    if (known) return known;
    const baselines = new Map();
    for (const layer of paint.layers)
        for (const g of layer.paints) {
            if (!g.ink) continue;
            const y = Math.round(g.matrix[5] * 100) / 100;
            const glyphs = baselines.get(y) ?? [];
            baselines.set(y, glyphs);
            glyphs.push([g.ink[0], g.ink[2], g.ink[3] - g.ink[1], g.fill]);
        }
    const lines = [];
    for (const [y, glyphs] of baselines) {
        glyphs.sort((a, b) => a[0] - b[0]);
        let run = null;
        for (const [start, end, tall, colour] of glyphs) {
            if (run && start - run[1] <= Math.max(run[3], tall)) {
                run[1] = Math.max(run[1], end);
                run[3] = Math.max(run[3], tall);
            } else lines.push((run = [start, end, y, tall, colour]));
        }
    }
    lines.sort((a, b) => a[2] - b[2] || a[0] - b[0]);
    litrynLinesOf.set(paint.prepared, lines);
    return lines;
};
