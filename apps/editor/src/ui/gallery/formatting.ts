// The gallery's formatting controls: an icon group, colour wells for each paint, a section with
// an Enabled switch, and number fields that preview while stepping and show a value in force.
import * as kit from '../kit';
import { type Say, group } from './frame';

const swatches: kit.Swatch[] = [
    { name: 'Ink', colour: 'black' },
    { name: 'Paper', colour: 'white' },
    { name: 'Accent', colour: 'royalblue' },
    { name: 'Warm', colour: 'darkorange' },
    { name: 'Marker', colour: 'khaki' },
];

function wells(say: Say) {
    const fill = kit.colourWell({
        label: 'Fill',
        kind: 'fill',
        value: 'Accent',
        swatches,
        none: true,
        test: 'kit.colour-well',
        onChange: (v) => say(`fill: ${v ?? 'None'}`),
    });
    const stroke = kit.colourWell({ label: 'Stroke', kind: 'stroke', value: 'Ink', swatches });
    stroke.setMixed(true);
    const text = kit.colourWell({ label: 'Text colour', kind: 'text', value: 'Warm', swatches });
    const highlight = kit.colourWell({
        label: 'Highlight',
        kind: 'highlight',
        value: 'Marker',
        swatches,
        none: true,
    });
    highlight.setDisabled('Select text first.');
    return [fill, stroke, text, highlight];
}

function dropCap(say: Say) {
    const section = kit.panelSection({
        title: 'Drop cap',
        enabled: false,
        enabledTest: 'kit.section-enabled',
        onEnabled: (on) => say(`drop cap: ${on}`),
    });
    section.classList.add('gallery__box');
    const lines = kit.numberField({
        label: 'Lines',
        value: '3',
        test: 'kit.number-preview',
        onPreview: (v) => v !== null && say(`lines preview: ${v}`),
        onCommit: (v) => say(`lines: ${v}`),
    });
    const size = kit.numberField({ label: 'Size', unit: 'pt', test: 'kit.number-in-force' });
    size.control.placeholder = '11pt';
    section.body.append(lines.element, size.element);
    return section;
}

export function formattingGroup(say: Say) {
    const character = kit.iconGroup({
        label: 'Character',
        test: 'kit.icon-group',
        items: [
            { value: 'strong', label: 'Strong', icon: 'bold', keys: 'Ctrl+B' },
            { value: 'emph', label: 'Emphasis', icon: 'italic', keys: 'Ctrl+I' },
            { value: 'underline', label: 'Underline', icon: 'underline', keys: 'Ctrl+U' },
            { value: 'strike', label: 'Strike', icon: 'strikethrough' },
        ],
        onToggle: (value, on) => say(`character: ${value} ${on}`),
    });
    character.show({ emph: 'mixed' });
    return group('Formatting controls', character, ...wells(say), dropCap(say));
}
