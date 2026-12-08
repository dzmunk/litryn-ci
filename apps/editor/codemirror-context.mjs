import { createHash } from 'node:crypto';
// Audited build-only opt-in for the exact installed @codemirror/view 6.43.14.
// Upstream bytes remain unmodified. No browser/user-agent impersonation.
export const viewHash = '73339f0c64071b55fc2d24e69ad6527a37068c2465b1fec3a50726923f3b7ea5';
export function enableExplicitContext(bytes) {
    if (createHash('sha256').update(bytes).digest('hex') !== viewHash)
        throw Error('CodeMirror EditContext audit hash mismatch');
    const text = bytes.toString('utf8');
    const from = 'window.EditContext && browser.android && view.constructor.EDIT_CONTEXT !== false';
    const to =
        'window.EditContext && (browser.android || view.constructor.EDIT_CONTEXT === true) && view.constructor.EDIT_CONTEXT !== false';
    if (text.split(from).length !== 2) throw Error('CodeMirror EditContext opt-in site changed');
    return text.replace(from, to);
}
