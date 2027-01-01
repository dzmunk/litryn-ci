// A picture's alternative text (LANGUAGE §5 `alt`), on a page or in text: its words, and the
// switch that marks it as decoration. A missing description and a deliberately decorative
// placement are distinct: only the switch writes the empty text, and clearing the words takes the
// option out.
import { say } from '../../messages/say';
import { make } from '../kit/dom';
import { fieldShell } from '../kit/field';
import { writeField } from '../kit/form_draft';
import { switchControl } from '../kit/switch';

/** `write` writes the text, '' for decoration and null for none, and gives why it was refused, ''
 * when it was not. */
export function alternativeText(o: {
    words: { test: string };
    decorative: { test: string };
    write: (text: string | null) => Promise<string>;
}) {
    const input = make('textarea', 'kit-field__input');
    input.rows = 2;
    input.placeholder = 'Describe the image';
    const words = fieldShell('Alternative text', input, o.words.test);
    let shown: { text: string | null } = { text: null };
    const decorative = switchControl({
        label: 'Decorative image',
        test: o.decorative.test,
        onChange: (on) => apply(on ? '' : null),
    });
    function apply(text: string | null) {
        const held = shown;
        if (text === held.text) return;
        words.setError(null);
        void o.write(text).then((reason) => {
            if (held !== shown || !reason) return;
            decorative.checked = held.text === '';
            words.setError(reason);
        });
    }
    input.addEventListener('change', () => apply(input.value || null));
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter' && !event.shiftKey && !event.isComposing) {
            event.preventDefault();
            input.blur();
        }
    });
    return {
        rows: [words.element, decorative],
        /** Shows the text of the object `key`: null when it writes none. */
        show(key: string, text: string | null) {
            shown = { text };
            words.setError(null);
            writeField(input, key, text ?? '');
            decorative.checked = text === '';
            words.setDisabled(text === '' ? say('properties.decorative') : '');
        },
        set hidden(hidden: boolean) {
            words.element.hidden = decorative.hidden = hidden;
        },
    };
}
