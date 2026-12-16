// One group chosen in Layers. Its #N belongs to the page tree held by the selection.
// New readings update the fields without replacing a draft for the same owner and value.
import { declaredArtwork } from '../../edits/geometry';
import { groupEdit, groupText } from '../../edits/group_fields';
import { paintOf, releaseColours } from '../../edits/paint_values';
import { shown } from '../../messages/say';
import type { GroupProperty } from '../../commands/object_property_commands';
import type { PublishingState } from '../../protocol';
import type { EditorState } from '../../state/slices';
import { clearDrafts, writeChecked, writeField } from '../kit/form_draft';
import { keepOptions } from '../kit/steady';
import type { UiContext } from '../shell/context';
import { groupRows, type GroupRows } from './group_rows';

function selected(state: EditorState) {
    const { subject } = state.selection;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        !subject.group ||
        !read ||
        read.key.document !== state.session.document ||
        read.graph.outcome !== 0 ||
        read.key.publication !== subject.publication
    )
        return null;
    const node = read.graph.nodes[Number(subject.key.slice(1))];
    if (node?.kind !== 'group' || !node.values) return null;
    return { subject, at: read.key, graph: read.graph, node, values: node.values };
}
type Group = NonNullable<ReturnType<typeof selected>>;
const ownerOf = (group: Group) => group.at.document + ':' + group.subject.key;

function choices(rows: GroupRows, name: string, ids: string[], value: string, none: string) {
    const field = rows[name].control as HTMLSelectElement;
    keepOptions(field, [['', none], ...ids.map((id) => [id, id] as const)], value);
}

// Only a blurred effect can take a gradient. A named paint keeps its source name.
function paints(graph: PublishingState, hard: boolean) {
    const names: string[] = [];
    for (const v of graph.values) {
        const paint = paintOf(v.spelled);
        if (paint && !(hard && paint.includes('gradient('))) names.push(v.id);
    }
    for (const { id } of releaseColours(graph.values)) names.push(id);
    return names;
}

function effect(rows: GroupRows, group: Group, which: 'shadow' | 'glow') {
    const shade = group.values[which];
    const owner = ownerOf(group);
    const put = (part: string, value: string) => {
        const field = rows[which + '-' + part];
        writeField(field.control, owner, value);
        field.setDisabled(!shade);
    };
    writeChecked(rows[which + '-on'].control, owner, !!shade);
    const hex = (shade?.paint ?? [0, 0, 0]).map((c) => c.toString(16).padStart(2, '0')).join('');
    put('paint', '#' + hex);
    const hard = !!shade && /^0+$/.test(shade.blur.numerator);
    choices(rows, which + '-swatch', paints(group.graph, hard), '', 'Choose…');
    rows[which + '-swatch'].setDisabled(!shade);
    if (which === 'shadow') {
        put('x', groupText(shade?.offset[0] ?? null, 'mm'));
        put('y', groupText(shade?.offset[1] ?? null, 'mm'));
    }
    put('blur', groupText(shade?.blur ?? null, 'mm'));
    put('opacity', groupText(shade?.opacity ?? null, '%'));
}

function fitting(rows: GroupRows, { graph, values: v, node }: Group) {
    const clips = graph.shapes.map((s) => s.id);
    if (v.box || v.clipBounds) clips.push('bounds');
    clips.push('outline');
    const clip = v.clipBounds ? 'bounds' : v.clipOutline ? 'outline' : v.clipId;
    choices(
        rows,
        'clip',
        clips,
        clip,
        node.effects.clip && !clip ? 'A geometry call, from source' : 'None',
    );
    const masks = graph.owners
        .filter((o) => o.kind === 'artwork' && declaredArtwork(o.id))
        .map((o) => o.id);
    choices(
        rows,
        'mask',
        masks,
        v.maskId,
        node.effects.mask && !v.maskId ? 'An inline mask, from source' : 'None',
    );
}

function display(rows: GroupRows, group: Group) {
    const { values: v, node } = group;
    const owner = ownerOf(group);
    const put = (name: string, value: string) => writeField(rows[name].control, owner, value);
    put('x', groupText(v.position?.[0] ?? null));
    put('y', groupText(v.position?.[1] ?? null));
    put('width', groupText(v.box?.[0] ?? null));
    put('height', groupText(v.box?.[1] ?? null));
    put('origin-x', groupText(v.origin?.[0] ?? null));
    put('origin-y', groupText(v.origin?.[1] ?? null));
    put('scale-x', groupText(v.scale?.[0] ?? null, '%'));
    put('scale-y', groupText(v.scale?.[1] ?? null, '%'));
    put('rotation', groupText(v.rotation));
    put('skew', groupText(v.skew?.[0] ?? null));
    put('skew-y', groupText(v.skew?.[1].numerator === '0' ? null : (v.skew?.[1] ?? null)));
    // A matrix replaces the named operations until removed.
    for (const name of [
        'x',
        'y',
        'origin-x',
        'origin-y',
        'scale-x',
        'scale-y',
        'rotation',
        'skew',
        'skew-y',
    ])
        rows[name].setDisabled(node.effects.matrix);
    put('fit', v.fit ?? '');
    put('content-align', v.contentAlign);
    put('arrange', v.arrange === 'none' ? '' : v.arrange);
    for (const name of ['rows', 'columns'] as const) {
        put(name, String(v[name] ?? ''));
        rows[name].setDisabled(v.arrange !== 'grid');
    }
    put('gap', groupText(v.gap, 'mm'));
    rows.gap.setDisabled(v.arrange === 'none');
    put('blend', v.blend ?? '');
    put('opacity', groupText(v.opacity, '%'));
    put('feather', groupText(v.feather, 'mm'));
    fitting(rows, group);
    effect(rows, group, 'shadow');
    effect(rows, group, 'glow');
}

export function createGroupProperties(ui: UiContext) {
    let group: Group | null = null;
    const { root, rows, matrix } = groupRows(commit);
    const fields = Object.values(rows);
    function text(name: string) {
        const control = rows[name].control;
        if (control instanceof HTMLInputElement && control.type === 'checkbox')
            return control.checked ? 'on' : '';
        return control.value.trim();
    }
    function commit(name: string) {
        const held = group;
        if (!held || rows[name]?.control.disabled) return;
        const row = rows[name] ?? rows.rotation;
        for (const field of fields) field.setError(null);
        try {
            const edit =
                name === 'matrix'
                    ? { field: 'matrix' as const, value: null }
                    : groupEdit(name, text);
            if (!edit) return;
            const property: GroupProperty = { ...edit, at: held.at, subject: held.subject };
            clearDrafts(fields.map((f) => f.control));
            void ui.commands.run('group.set', property).then((result) => {
                if (group === held && result.kind === 'refused') row.setError(result.reason);
            });
        } catch (error) {
            row.setError(shown(error));
        }
    }
    const unwatch = ui.store.watch(
        selected,
        (next) => {
            if (!next || !group || ownerOf(next) !== ownerOf(group)) {
                clearDrafts(fields.map((f) => f.control));
                for (const field of fields) field.setError(null);
            }
            group = next;
            root.hidden = !next;
            if (!next) return;
            matrix.hidden = !next.node.effects.matrix;
            display(rows, next);
        },
        (a, b) => a?.at === b?.at && a?.subject === b?.subject,
    );
    return { root, destroy: unwatch };
}
