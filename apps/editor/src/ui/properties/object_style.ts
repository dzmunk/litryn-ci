// The selected object's own style and the mask on a group that encloses it alone.
// A new mask may wrap the object. Only the native page tree planner edits either.
import { declaredArtwork } from '../../edits/geometry';
import { createObjectWrap } from './object_wrap';
import { appearanceNode } from '../../edits/object_change';
import { nameableStyle } from '../../edits/styles';
import { say } from '../../messages/say';
import type { EditorState } from '../../state/slices';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { applyMenuItem, menuButton } from '../kit/menu';
import { selectField } from '../kit/select_field';
import { runCommand, type UiContext } from '../shell/context';

function selected(state: EditorState) {
    const { subject } = state.selection;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        !subject.key ||
        !read ||
        read.key.document !== state.session.document ||
        read.graph.outcome !== 0 ||
        read.key.publication !== subject.publication
    )
        return null;
    const { graph } = read;
    const index = appearanceNode(graph, subject.key);
    if (index === null) return null;
    const object = graph.nodes[index];
    if (!object || !!subject.group !== (object.kind === 'group')) return null;
    const parent = object.parent === null ? null : graph.nodes[object.parent];
    const alone =
        parent?.kind === 'group' && object.parent === index - 1 && parent.end === object.end;
    return {
        subject,
        graph,
        at: read.key,
        style: object.ownStyle === undefined ? '' : graph.styles[object.ownStyle].id,
        mask: alone && parent.effects.mask ? parent.values?.maskId || '#inline' : '',
    };
}
type Reading = NonNullable<ReturnType<typeof selected>>;
const choice = (value: string) => ({ value, label: value || 'None' });

function styleMenu(ui: UiContext, current: () => Reading | null) {
    const edit = (name: string) => ({
        label: 'Edit Style…',
        test: 'object-style.edit',
        disabled: !name,
        reason: say('properties.no-style'),
        onSelect: () => {
            const id = current()?.style;
            if (id) runCommand(ui, 'style.edit', id);
        },
    });
    const menu = menuButton({
        label: 'Object Style Actions',
        test: 'object-style.menu',
        icon: 'panelMenu',
        iconOnly: true,
        variant: 'quiet',
        items: [edit('')],
    });
    return { menu, edit };
}

function maskControl(current: () => Reading | null, apply: (value: string) => void) {
    const mask = selectField({
        label: 'Mask',
        test: 'object.mask',
        choices: [],
        onChange: (value) => {
            applyMask.disabled = value === current()?.mask;
        },
    });
    const applyMask = button({
        label: 'Apply mask',
        test: 'object.mask-apply',
        title: 'Paint this object through an artwork. A group wraps it if needed.',
        onClick: () => apply(mask.control.value),
    });
    mask.row.append(applyMask);
    mask.element.classList.add('properties__applied');
    return { mask, applyMask };
}

function controls(ui: UiContext, current: () => Reading | null) {
    const style = selectField({
        label: 'Object style',
        test: 'object-style.choice',
        choices: [],
        onChange: (value) => apply('style', value),
    });
    const { menu, edit } = styleMenu(ui, current);
    style.row.append(menu);
    const { mask, applyMask } = maskControl(current, (value) => apply('mask', value));
    function apply(field: 'style' | 'mask', value: string) {
        const held = current();
        if (!held || value === held[field]) return;
        const control = field === 'style' ? style : mask;
        const arg = { field, value: value || null, subject: held.subject, at: held.at };
        control.setError(null);
        void ui.commands
            .run(held.subject.group ? 'group.set' : 'object.appearance', arg)
            .then((outcome) => {
                if (current() !== held || outcome.kind !== 'refused') return;
                control.control.value = held[field];
                control.setError(outcome.reason);
                if (field === 'mask') applyMask.disabled = true;
            });
    }
    const show = (object: Reading) => {
        style.setError(null);
        mask.setError(null);
        style.setChoices([
            choice(''),
            ...object.graph.styles
                .map((s) => s.id)
                .filter(nameableStyle)
                .map(choice),
        ]);
        style.control.value = object.style;
        applyMenuItem(
            menu.querySelector<HTMLButtonElement>('.kit-menu__item')!,
            edit(object.style),
        );
        const names = object.graph.owners.filter(
            (o) => o.kind === 'artwork' && declaredArtwork(o.id),
        );
        const inline =
            object.mask === '#inline'
                ? [{ value: object.mask, label: 'Inline mask', disabled: true }]
                : [];
        mask.setChoices([choice(''), ...inline, ...names.map((o) => choice(o.id))]);
        mask.control.value = object.mask;
        applyMask.disabled = true;
        mask.element.hidden = !!object.subject.group || (!names.length && !object.mask);
    };
    return { style, mask, show };
}

export function createObjectStyle(ui: UiContext) {
    let current: Reading | null = null;
    const root = make('div', 'properties');
    const fields = controls(ui, () => current);
    root.append(fields.style.element, fields.mask.element);
    const destroy = ui.store.watch(
        selected,
        (next) => {
            root.hidden = !next;
            current = next;
            if (next) fields.show(next);
        },
        (a, b) => a?.at === b?.at && a?.subject === b?.subject,
    );
    const wrap = createObjectWrap(ui);
    const container = make('div', 'properties');
    container.append(root, wrap.root);
    return {
        root: container,
        destroy: () => {
            destroy();
            wrap.destroy();
        },
    };
}
