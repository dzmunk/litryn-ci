// The dimensions and settings of a page placement. A read in flight keeps the
// previous row in place, inert, only for the same object in the same document.
import type { EditorState } from '../../state/slices';
import { make } from '../kit/dom';
import { showBound } from '../properties/field_rows';
import { graphicFacts } from '../properties/graphic_facts';
import { imageFacts, type ImageFacts } from '../properties/image_facts';
import { fitField, replacement } from '../properties/image_fields';
import { columnFields, textInsetFields } from '../properties/frame_fields';
import { type FrameFacts, frameFacts } from '../properties/object_facts';
import {
    type LengthFields,
    type Placement,
    positionFields,
    watchPosition,
} from '../properties/page_geometry';
import type { UiContext } from './context';
import { toolbarOverflow } from './toolbar_overflow';

function placement(state: EditorState) {
    const subject = state.selection.subject;
    if (subject.kind !== 'object' || !subject.key || subject.group || subject.artworkUse)
        return null;
    const { session, publication, model } = state;
    const at = model.publishing?.key;
    if (
        !at ||
        at.document !== session.document ||
        at.revision !== session.revision ||
        at.publication !== subject.publication ||
        at.publication !== publication.id
    )
        return { waiting: subject.key, document: session.document, facts: null };
    const facts = frameFacts(state) ?? graphicFacts(state) ?? imageFacts(state);
    return { waiting: null, document: session.document, facts };
}

function controls<F extends Placement>(ui: UiContext, current: () => F | null) {
    const b: LengthFields<F> = {
        bound: [],
        write(field, marked, value) {
            const target = current();
            if (!target) return;
            const { key, document } = target;
            const change = { key, document, field, value };
            void ui.commands.run('object.set', change, true).then((result) => {
                if (result.kind !== 'refused' || current() !== target) return;
                const entry = b.bound.find((entry) => entry.field === marked);
                if (!entry || (entry.field.value ?? entry.field.control.value) !== value) return;
                const original = entry.show(target).value;
                if (entry.field.value !== undefined) entry.field.value = original;
                else entry.field.control.value = original;
            });
        },
    };
    return b;
}

function addFields(ui: UiContext, row: HTMLElement, current: () => Placement | null) {
    const b = controls(ui, current);
    const frame = controls<FrameFacts>(ui, () => {
        const target = current();
        return target?.kind === 'frame' ? target : null;
    });
    const picture = () => {
        const target = current();
        return target?.kind === 'image' ? target : null;
    };
    const image = controls(ui, picture);
    const replace = replacement(ui, {
        test: 'placement.replace',
        file: { test: 'placement.replace-file' },
    });
    const dimensions = positionFields(b, {
        x: { test: 'placement.x' },
        y: { test: 'placement.y' },
        width: { test: 'placement.width' },
        height: { test: 'placement.height' },
    });
    const settings = [
        ...columnFields(frame, { test: 'placement.columns' }, { test: 'placement.gutter' }),
        ...textInsetFields(
            frame,
            { test: 'placement.inset', lead: { icon: 'inset' } },
            { test: 'placement.vertical-align', lead: { icon: 'align-center-vertical' } },
        ),
    ];
    const fit = fitField(image, { test: 'placement.fit', lead: { icon: 'fit' } });
    for (const element of [...dimensions, ...settings, fit]) {
        element.classList.add('action-bar__length');
        row.append(element);
    }
    row.append(replace.root);
    const show = (next: Placement) => {
        for (const item of b.bound) showBound(item, next);
        if (next.kind === 'frame') for (const item of frame.bound) showBound(item, next);
        if (next.kind === 'image') {
            for (const item of image.bound) showBound(item, next);
            replace.show(next);
        }
        const hideFrame = next.kind !== 'frame';
        const hideImage = next.kind !== 'image';
        if (settings[0]!.hidden === hideFrame && fit.hidden === hideImage) return false;
        for (const field of settings) field.hidden = hideFrame;
        fit.hidden = replace.root.hidden = hideImage;
        return true;
    };
    return { b, show };
}

export function pageToolbar(ui: UiContext) {
    const row = make('div', 'action-bar__geometry');
    let shown: Placement | null = null;
    const current = (): Placement | null => (bar.root.inert ? null : shown);
    const { b, show } = addFields(ui, row, current);
    const bar = toolbarOverflow(row);
    const destroy = () => {
        stop();
        bar.destroy();
    };
    const stop = ui.store.watch(
        (s) =>
            [
                s.selection.subject,
                s.model.publishing,
                s.session.document,
                s.session.revision,
                s.publication.id,
            ] as const,
        () => {
            const reading = placement(ui.store.get());
            if (shown && reading?.document === shown.document && reading.waiting === shown.key) {
                bar.root.inert = true;
                return;
            }
            shown = reading?.facts ?? null;
            bar.root.inert = false;
            bar.root.hidden = !shown;
            if (shown && show(shown)) bar.fit();
        },
        (a, b) => a.every((part, k) => part === b[k]),
    );
    return {
        root: bar.root,
        destroy: watchPosition(ui, b, () => shown, destroy),
    };
}
