// The chosen object's text wrap in its toolbar: what text does at it, as icons, then the side it
// takes and the gap kept where the wrap uses them. The same readings and commands as Properties'
// Text wrap; where no text can wrap the object, or follow its shape, an icon's tooltip says why.
import { type TextWrap, wrapChange, type WrapField, wrapRefused } from '../../commands/text_wrap';
import { LENGTH_UNITS } from '../../edits/pages';
import {
    evenGap,
    NO_GAP,
    SIDE_CHOICES,
    sided,
    typedGap,
    WRAP_CHOICES,
    type WrapGap,
} from '../../edits/text_wrap';
import { compactField, showRead } from '../kit/field';
import { numberField } from '../kit/number_field';
import { segmented } from '../kit/segmented';
import { selectField } from '../kit/select_field';
import { watchWrap } from '../properties/wrap_watch';
import { type Given, type UiContext, runGiven, showing } from './context';

type Hooks = Record<'wrap' | 'side' | 'gap', { test: string }>;

function controls(
    hooks: Hooks,
    write: (field: WrapField, value: string) => void,
    shown: () => WrapGap,
) {
    const kind = segmented({
        label: 'Text wrap',
        iconOnly: true,
        ...hooks.wrap,
        choices: WRAP_CHOICES.map((each) => ({
            ...each,
            title: `Text wrap: ${each.label.toLowerCase()}`,
        })),
        onChange: (value) => write('wrap', value),
    });
    const side = selectField({
        label: 'Side its text takes',
        ...hooks.side,
        choices: SIDE_CHOICES,
        onChange: (value) => write('wrap-side', value),
    });
    compactField(side, 'Side');
    const gap = numberField({
        label: 'Gap to its text',
        units: LENGTH_UNITS,
        placeholder: NO_GAP,
        anyEntry: true,
        ...hooks.gap,
        onCommit: (value) => write('wrap-gap', typedGap(value, shown())),
    });
    compactField(gap, 'Gap');
    for (const field of [side, gap]) field.element.classList.add('action-bar__length');
    return { kind, side, gap };
}

/** The controls, in order, for the toolbar of the objects on a page (`object`) or of those in
 * text; `changed` is called once what they show has. */
export function wrapTools(
    ui: UiContext,
    subject: 'object' | 'in-text',
    hooks: Hooks,
    changed: () => void,
) {
    let wrapped: TextWrap | null = null;
    const now = showing(ui, subject === 'object' ? 'publishing' : 'textObjects');
    const write = (name: WrapField, value: string) => {
        const target = wrapped;
        if (!target) return;
        const { command, arg } = wrapChange(target, name, value);
        const given: Given = name === 'wrap' ? { control: kind } : name === 'wrap-gap' ? gap : side;
        void runGiven(ui, now, given, command, arg).then((result) => {
            if (result.kind === 'refused' && wrapped === target) show(target);
        });
    };
    const { kind, side, gap } = controls(hooks, write, () => wrapped?.gap ?? '');
    function show(wrap: TextWrap | null) {
        kind.hidden = !wrap;
        side.element.hidden = !wrap || !sided(wrap.kind);
        gap.element.hidden = !wrap || wrap.kind === 'none';
        if (!wrap) return;
        const known = WRAP_CHOICES.some(({ value }) => value === wrap.kind);
        showRead(kind, () => void (kind.value = known ? wrap.kind : null));
        for (const { value } of WRAP_CHOICES) kind.refuse(value, wrapRefused(wrap, value));
        showRead(side.control, () => void (side.control.value = wrap.side));
        const length = evenGap(wrap.gap, wrap.facing);
        showRead(gap.control, () => {
            gap.setMixed(length === null);
            gap.value = length ?? '';
        });
    }
    const destroy = watchWrap(ui, (wrap) => {
        wrapped = ui.store.get().selection.subject.kind === subject ? wrap : null;
        show(wrapped);
        changed();
    });
    return {
        elements: [kind, side.element, gap.element] as HTMLElement[],
        /** Whether they show an object's wrap. */
        get shown() {
            return !!wrapped;
        },
        destroy,
    };
}
