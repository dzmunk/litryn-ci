// The selected object's own style and the mask on a group that encloses it alone.
// A new mask may wrap the object. Only the native page tree planner edits either.
import { declaredArtwork } from '../../edits/geometry';
import { appearanceNode } from '../../edits/object_change';
import { nameableStyle } from '../../edits/styles';
import { say } from '../../messages/say';
import type { EditorState } from '../../state/slices';
import { make } from '../kit/dom';
import { menuButton } from '../kit/menu';
import { selectField } from '../kit/select_field';
import { runCommand, type UiContext } from '../shell/context';
import { watchObject } from './object_reading';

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
        key: subject.key,
        document: read.key.document,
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
    return menuButton({
        label: 'Object Style Actions',
        test: 'object-style.menu',
        icon: 'panelMenu',
        iconOnly: true,
        variant: 'quiet',
        items: () => [
            {
                label: 'Edit Style…',
                test: 'object-style.edit',
                disabled: current()?.style ? '' : say('properties.no-style'),
                onSelect: () => {
                    const id = current()?.style;
                    if (id) runCommand(ui, 'style.edit', id);
                },
            },
        ],
    });
}

function controls(ui: UiContext, current: () => Reading | null) {
    const style = selectField({
        label: 'Object style',
        test: 'object-style.choice',
        choices: [],
        onChange: (value) => apply('style', value),
    });
    const menu = styleMenu(ui, current);
    style.row.append(menu);
    const mask = selectField({
        label: 'Mask',
        test: 'object.mask',
        choices: [],
        onChange: (value) => apply('mask', value),
    });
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
        menu.refresh();
        const names = object.graph.owners.filter(
            (o) => o.kind === 'artwork' && declaredArtwork(o.id),
        );
        const inline =
            object.mask === '#inline'
                ? [
                      {
                          value: object.mask,
                          label: 'Inline mask',
                          disabled: say('properties.set-in-source'),
                      },
                  ]
                : [];
        mask.setChoices([choice(''), ...inline, ...names.map((o) => choice(o.id))]);
        mask.control.value = object.mask;
        mask.element.hidden = !!object.subject.group || (!names.length && !object.mask);
    };
    return { style, mask, show };
}

export function createObjectStyle(ui: UiContext) {
    let current: Reading | null = null;
    const root = make('div', 'properties properties__above');
    const fields = controls(ui, () => current);
    root.append(fields.style.element, fields.mask.element);
    const destroy = watchObject(
        ui,
        selected,
        (next) => {
            root.hidden = !next;
            current = next;
            if (next) fields.show(next);
        },
        (a, b) => a?.at === b?.at && a?.subject === b?.subject,
    );
    return { root, destroy };
}
