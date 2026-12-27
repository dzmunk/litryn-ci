// Provenance: a small mark beside a field saying where its value comes from.
import provenanceCss from './provenance.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Hooked, hooked, make, setAttribute } from './dom';
import { type MenuItem, contextMenu } from './menu';
import { tooltip } from './tooltip';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(provenanceCss);

export type Origin = 'inherited' | 'overridden' | 'default';
export type KitProvenance = HTMLButtonElement & { set(origin: Origin, source: string): void };
type ProvenanceOptions = Hooked & {
    origin: Origin;
    /** Where the value lives: "style Body", "paragraph 2", "the engine's default". */
    source: string;
    field: string;
    resetTest?: string;
    onReset?: () => void;
};

const WORDS: Record<Origin, string> = {
    inherited: 'From',
    overridden: 'Written on',
    default: 'Default:',
};

/** Inherited (from a style), overridden here (written on this object), or default (not written
 * anywhere). Its tooltip names where the value lives; its menu (click, the context menu or
 * Shift+F10) offers Reset, which only an override has. */
export function provenance(options: ProvenanceOptions): KitProvenance {
    const mark = hooked(make('button', 'kit-provenance'), options.test) as KitProvenance;
    mark.type = 'button';
    let origin = options.origin,
        source = options.source;
    const describe = () => `${WORDS[origin]} ${source}`;
    mark.set = (o, s) => {
        origin = o;
        source = s;
        setAttribute(mark, 'data-origin', o);
        setAttribute(mark, 'aria-label', `${options.field}: ${describe()}`);
        setAttribute(mark, 'data-tooltip', describe());
    };
    mark.set(origin, source);
    tooltip(mark, describe());
    const items = (): MenuItem[] => [
        { label: describe(), disabled: true, onSelect: () => {} },
        'separator',
        {
            label: 'Reset',
            test: options.resetTest,
            disabled: origin !== 'overridden' || !options.onReset,
            onSelect: () => options.onReset?.(),
        },
    ];
    const menu = contextMenu(mark, `${options.field} value`, items);
    mark.addEventListener('click', () => {
        const r = mark.getBoundingClientRect();
        menu.open(r.left, r.bottom);
    });
    return mark;
}
