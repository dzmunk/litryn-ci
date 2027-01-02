// Layers › Shapes and artwork: the declared outlines and artworks, the things a clip or mask
// names. Dragging one onto a group says which it writes; Convert to path replaces a boolean
// outline's operands with its plain rings, a `\path` of its own; Rename renames an outline where
// it is declared and where it is drawn; Place on Page writes a use of an artwork. Each row stays
// while its outline or artwork is declared alike (`keyedRows`), so what is typed in it and a press
// on it outlast a change elsewhere; a row whose thing is gone goes with it.
import { declaredArtwork } from '../../edits/geometry';
import { say } from '../../messages/say';
import type { PublishingChange, PublishingState } from '../../protocol';
import { keyedRows } from '../kit/steady';
import { tooltip } from '../kit/tooltip';

type Input = { id: string; text: string };
type Source = { kind: 'shape'; id: string } | { kind: 'artwork'; id: string; required: Input[] };

type SourcePorts = {
    /** A change by the keys it names, read on the graph the panel shows: why it did nothing, the
     * value asked said where it was asked (`refused`), or ''. */
    change(asked: PublishingChange, refused?: string): Promise<string>;
    /** A press on a row's grip, which may drag it onto a group. */
    drag(event: PointerEvent, handle: HTMLElement, source: Pick<Source, 'kind' | 'id'>): void;
    /** The page chosen in Pages, where a use is placed. */
    page(): string;
    /** Says under the list what the last action said. */
    report(text: string): void;
};

/* A declared outline's name, with where it is drawn, joins a boolean and clips, changes
 * together: one Undo step. */
function renameForm(id: string, ports: SourcePorts) {
    const rename = document.createElement('form');
    rename.className = 'layer-source-rename';
    const field = document.createElement('input');
    field.value = id;
    field.dataset.test = 'layers.source-name';
    field.setAttribute('aria-label', `New name for ${id}`);
    const apply = document.createElement('button');
    apply.textContent = 'Rename';
    apply.dataset.rename = id;
    apply.dataset.test = 'layers.source-rename';
    rename.append(field, apply);
    rename.addEventListener('submit', (event) => {
        event.preventDefault();
        const wanted = field.value.trim();
        if (!wanted || wanted === id) return;
        ports.report('');
        void ports.change({ kind: 'page-tree', action: 'rename', ids: [id], name: wanted });
    });
    return rename;
}

/* Place on Page: a use of a declared artwork on the page chosen in Pages, drawn where its artwork
 * is drawn, with what it gives each input that has no default (LANGUAGE §3). One Undo step; the
 * placed use's inputs are then the instance inspector's. */
function placeForm(artwork: string, required: readonly Input[], ports: SourcePorts) {
    const form = document.createElement('form');
    form.className = 'layer-source-place';
    const fields = required.map((input) => {
        const field = document.createElement('input');
        field.dataset.test = 'layers.source-input';
        field.dataset.testKey = input.id;
        field.placeholder = `${input.id}: ${input.text}`;
        field.setAttribute('aria-label', `${input.id} for the placed ${artwork}`);
        field.autocomplete = 'off';
        return field;
    });
    const place = document.createElement('button');
    place.textContent = 'Place on Page';
    place.dataset.test = 'layers.source-place';
    tooltip(place, 'A use of this artwork on the page chosen in Pages');
    form.append(...fields, place);
    form.addEventListener('submit', (event) => {
        event.preventDefault();
        ports.report('');
        const inputs = required
            .map((input, k): [string, string] => [input.id, fields[k]!.value.trim()])
            .filter(([, value]) => value);
        const asked = { kind: 'use-place' as const, artwork, pageId: ports.page(), inputs };
        void ports.change(asked, say('layers.place-refused', { artwork })).then((said) => {
            ports.report(said);
            if (!said) for (const field of fields) field.value = '';
        });
    });
    return form;
}

function sourceRow(source: Source, ports: SourcePorts) {
    const { kind, id } = source;
    const li = document.createElement('li');
    li.dataset.source = id;
    li.dataset.test = 'layers.source';
    li.dataset.kind = kind;
    const handle = document.createElement('span');
    handle.className = 'layer-chip';
    handle.dataset.test = 'layers.source-grip';
    handle.textContent = `${kind === 'shape' ? '◇' : '▣'} ${id}`;
    tooltip(
        handle,
        kind === 'shape'
            ? 'Drag onto a group, or the group holding an image, to clip it.'
            : 'Drag onto a group to mask it.',
    );
    handle.addEventListener('pointerdown', (event) => ports.drag(event, handle, { kind, id }));
    li.append(handle);
    if (source.kind === 'artwork') li.append(placeForm(id, source.required, ports));
    else {
        const convert = document.createElement('button');
        convert.textContent = 'Convert to path';
        convert.dataset.convert = id;
        convert.dataset.test = 'layers.source-convert';
        convert.addEventListener('click', () => {
            ports.report('');
            void ports.change({ kind: 'page-tree', action: 'materialize', ids: [id] });
        });
        li.append(convert, renameForm(id, ports));
    }
    return li;
}

/** The section's list: `show(graph)` shows its declared outlines and artworks, and says whether
 * there are any. */
export function layerSources(list: HTMLElement, ports: SourcePorts) {
    const rows = keyedRows<Source>(list, {
        key: (source) => `${source.kind} ${source.id}`,
        // An artwork's row holds a field for each input with no default.
        same: (was, now) => JSON.stringify(was) === JSON.stringify(now),
        make: (source) => sourceRow(source, ports),
    });
    return (graph: PublishingState) => {
        rows([
            ...graph.shapes.map((shape): Source => ({ kind: 'shape', id: shape.id })),
            ...graph.owners.flatMap((owner, at): Source[] =>
                owner.kind === 'artwork' && declaredArtwork(owner.id)
                    ? [
                          {
                              kind: 'artwork',
                              id: owner.id,
                              required: graph.inputs
                                  .filter((input) => input.owner === at && input.required)
                                  .map(({ id, text }) => ({ id, text })),
                          },
                      ]
                    : [],
            ),
        ]);
        return list.children.length > 0;
    };
}
