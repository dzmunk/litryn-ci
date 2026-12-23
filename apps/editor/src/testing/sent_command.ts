// A visual command as a test's session reads it: what it says it wrote, and what it answers of a
// paste's source.

export interface Sent {
    text?: string;
    action?: number;
    target?: string[];
    formats?: number;
    source?: string;
}

export function saidOf(sent: Sent) {
    if (sent.action) return `action ${sent.action} ${sent.target?.[5] ?? ''}`.trim();
    const formats = sent.formats ? ` in formats ${sent.formats}` : '';
    return (sent.text || 'nothing') + formats + (sent.source ? ` as ${sent.source}` : '');
}

/** A paste of a call the document has not: its plain text is what is written. */
export function pasteAnswer(sent: Sent) {
    const name = /^\\(\w+)/.exec(sent.source ?? '')?.[1];
    return name === 'nothere' ? { reason: 'command', name, problem: null } : null;
}
