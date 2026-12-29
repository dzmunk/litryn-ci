// The gallery's fields in their states: typed, mixed, refused, disabled and busy.
import * as kit from '../kit';
import { type Say, group } from './frame';

function stateFields(say: Say) {
    const disabled = kit.numberField({
        label: 'Height',
        value: '40mm',
        unit: 'mm',
        test: 'kit.number-disabled',
    });
    disabled.setDisabled('Its shape gives its height.');
    const mixed = kit.selectField({
        label: 'Style',
        choices: [
            { value: 'body', label: 'Body' },
            { value: 'caption', label: 'Caption' },
        ],
        value: null,
        test: 'kit.select-mixed',
        onChange: (v) => say(`select-mixed: ${v}`),
    });
    const mixedNumber = kit.numberField({ label: 'Leading', unit: 'pt', test: 'kit.number-mixed' });
    mixedNumber.setMixed(true);
    const erroneous = kit.textField({ label: 'Id', value: 'two words', test: 'kit.text-error' });
    erroneous.setError('An id is one word');
    const busy = kit.textField({ label: 'Title', value: 'Lower Reach', test: 'kit.text-loading' });
    busy.setLoading(true);
    return [disabled, mixed, mixedNumber, erroneous, busy];
}

export function fieldsGroup(say: Say) {
    const text = kit.textField({
        label: 'Name',
        value: 'Body',
        test: 'kit.text',
        onCommit: (v) => say(`text: ${v}`),
    });
    const number = kit.numberField({
        label: 'Width',
        value: '92mm',
        unit: 'mm',
        units: ['mm', 'pt', 'in', 'cm', 'pc'],
        test: 'kit.number',
        onCommit: (v) => say(`number: ${v}`),
    });
    const select = kit.selectField({
        label: 'Blend',
        choices: [
            { value: 'normal', label: 'Normal' },
            { value: 'multiply', label: 'Multiply' },
            { value: 'screen', label: 'Screen' },
        ],
        value: 'normal',
        test: 'kit.select',
        onChange: (v) => say(`select: ${v}`),
    });
    const colour = kit.colourField({
        label: 'Fill',
        value: '#315cc7',
        test: 'kit.colour',
        onChange: (v) => say(`colour: ${v}`),
    });
    const fields = group(
        'Fields',
        ...[text, number, select, colour, ...stateFields(say)].map((f) => f.element),
    );
    fields.classList.add('gallery__group--fields');
    return fields;
}
