// Properties for a group, or for the turn, scale and effects of one selected object: each field is
// written on it as one checked page tree edit and one Undo step, the engine writing its options
// (LANGUAGE §5), a refusal shown under the field that failed.
import { groupEdit } from '../../edits/group_fields';
import { say, shown } from '../../messages/say';
import { make } from '../kit/dom';
import { keepGiven } from '../kit/field';
import { type UiContext, showing } from '../shell/context';
import { type Marked, committer, type Refusal, refusal } from './field_commit';
import type { Build } from './field_rows';
import { type GroupFacts, groupFacts, sameGroup } from './group_facts';
import { groupRows } from './group_rows';
import { watchObject } from './object_reading';
import { swatchesOf } from './swatches';

/** What the field `name` writes, `text` what it and the others hold. A flip is worked out as it is
 * made, on the group as it then is. */
function change(name: string, text: (name: string) => string) {
    if (name === 'flip-x' || name === 'flip-y') return { turn: name };
    return name === 'matrix' ? { field: name, value: null } : groupEdit(name, text);
}

const BOX: Record<string, string> = { width: 'height', height: 'width' };

/** A width or a height alone makes no box: given so it stands, and says so, until the other is
 * there too or neither is. */
function halfBoxes(ui: UiContext, error: Refusal) {
    const now = showing(ui, 'publishing');
    const waiting = new Map<Marked, () => void>();
    return {
        wait(field: Marked) {
            error.show(field, say('layers.both-width-height'));
            if (!waiting.has(field)) waiting.set(field, keepGiven(field.control, now));
        },
        end() {
            for (const [field, answered] of waiting) {
                answered();
                error.clear(field);
            }
            waiting.clear();
        },
    };
}

export function createGroupProperties(ui: UiContext) {
    const root = make('div', 'properties');
    const line = make('p');
    line.dataset.test = 'group.error';
    const error = refusal(line);
    const commit = committer(ui);
    const halves = halfBoxes(ui, error);
    let facts: GroupFacts | null = null;
    const b: Build<GroupFacts> = {
        bound: [],
        paints: [],
        corner: 'all',
        edge: 'top',
        write(name, field, value) {
            if (!facts) return;
            const { at, subject, group, values } = facts;
            const text = (other: string) =>
                other === name
                    ? value.trim()
                    : (b.bound.find((each) => each.name === other)?.field.value ??
                      values[other] ??
                      '');
            if (BOX[name] && !text(name) !== !text(BOX[name])) return halves.wait(field);
            try {
                const edit = { ...change(name, text), at, subject };
                void commit(field, group ? 'group.set' : 'object.transform', edit, error).then(
                    () => BOX[name] && halves.end(),
                );
            } catch (reason) {
                field.back?.();
                error.show(field, shown(reason));
            }
        },
        redraw: () => {},
    };
    const { sections, show } = groupRows(b);
    root.append(...sections, line);
    const destroy = watchObject(
        ui,
        groupFacts,
        (next) => {
            if (next?.key !== facts?.key || next?.document !== facts?.document) {
                halves.end();
                error.clear();
            }
            facts = next;
            root.hidden = !next;
            if (!next) return;
            const swatches = swatchesOf(ui.store.get());
            for (const field of b.paints) field.setSwatches(swatches);
            show(next);
        },
        sameGroup,
    );
    return { root, destroy };
}
