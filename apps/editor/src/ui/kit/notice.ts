// Notices: a message bar with its actions, in a tone; and an empty state, one short line where
// content would be.
import './notice.css';
import { type Hooked, hooked, make } from './dom';

type Tone = 'info' | 'warning' | 'danger';
type KitNotice = HTMLElement & { setText(text: string): void };

/** A bar saying something about the document and offering what can be done about it (a refusal,
 * a document waiting for trust). Warning and info are polite status; danger is an alert. */
export function notice(
    options: Hooked & { tone: Tone; text: string; actions?: HTMLElement[] },
): KitNotice {
    const bar = hooked(make('div', 'kit-notice'), options.test) as unknown as KitNotice;
    bar.dataset.tone = options.tone;
    bar.setAttribute('role', options.tone === 'danger' ? 'alert' : 'status');
    const text = make('span', 'kit-notice__text', options.text);
    bar.append(text, ...(options.actions ?? []));
    bar.setText = (value) => {
        text.textContent = value;
    };
    return bar;
}
