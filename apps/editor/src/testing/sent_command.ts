// A visual command as a test's session reads it: what it says it wrote, and what it answers of a
// paste's source.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import type { TypedFormat } from '../protocol';

export interface Sent {
    text?: string;
    action?: number;
    target?: string[];
    formats?: readonly TypedFormat[];
    source?: string;
    /** A format is made at the page's selection, else at Source's. */
    visual?: boolean;
    /** The typing run a typed key goes on in. */
    typing?: number;
}

/** A format of the text typed at a caret, in words: "kept at 2" by the edit that made revision 2,
 * "strong", "no strong", "font-size 20pt", "style lead". */
function formatSaid(format: TypedFormat) {
    if ('kept' in format) return `kept at ${format.kept}`;
    if ('wrapper' in format) return (format.on ? '' : 'no ') + WRAPPERS[format.wrapper];
    if ('style' in format) return `style ${format.style}`;
    if ('bound' in format) return `${format.bound.field} ${format.bound.value}`;
    const { field, inherit, value, text } = format.property;
    const points = value && (Number(value.numerator) / Number(value.denominator)) * 72;
    return inherit ? `no ${field}` : `${field} ${text ?? `${points}pt`}`;
}

export function saidOf(sent: Sent) {
    if (sent.action) return `action ${sent.action} ${sent.target?.[5] ?? ''}`.trim();
    const formats = sent.formats ? ` in ${sent.formats.map(formatSaid).join(', ')}` : '';
    return (sent.text || 'nothing') + formats + (sent.source ? ` as ${sent.source}` : '');
}

/** A paste of a call the document has not: its plain text is what is written. */
export function pasteAnswer(sent: Sent) {
    const name = /^\\(\w+)/.exec(sent.source ?? '')?.[1];
    return name === 'nothere' ? { reason: 'command', name, problem: null } : null;
}
