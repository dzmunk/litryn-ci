// What Properties' header names (the workspace design's Properties): the subject's kind and where
// it is, and which of the sections Properties holds apply to it: a page's with nothing
// selected, text's for a caret or a range, an object's for a selected object.
import type { EditorState, ParagraphReading } from '../../state/slices';

/** The sections that apply: a page's (nothing selected), text's, an object's, an object's
 * written in text, or one's a call made there. */
export type PropertiesScope = 'page' | 'text' | 'object' | 'group' | 'in-text' | 'made';

export interface FrameHeader {
    scope: PropertiesScope;
    /** The subject's kind: Page, Text, Text frame, Image, Rectangle, … */
    kind: string;
    /** Where it is: `page 2 of 5`, `page 2`; empty when unknown. */
    where: string;
}

/** The header of the selection's subject. */
export function frameHeader(state: EditorState): FrameHeader {
    const subject = state.selection.subject;
    if (subject.kind === 'object' || subject.kind === 'in-text' || subject.kind === 'made')
        return {
            scope: subject.kind === 'object' && subject.group ? 'group' : subject.kind,
            kind: subject.kind === 'made' ? 'Object' : subject.what,
            where: subject.page ? `page ${subject.page}` : '',
        };
    if (subject.kind === 'text') return { scope: 'text', kind: 'Text', where: textWhere(state) };
    const read = state.model.publishing;
    const pages =
        read && read.key.document === state.session.document && read.graph.outcome === 0
            ? read.graph.pages
            : null;
    const index = pages?.findIndex((p) => p.id === state.selection.page) ?? -1;
    // A document without pages shows only the document's sections.
    if (pages && !pages.length) return { scope: 'page', kind: 'Document', where: '' };
    if (!pages) return { scope: 'page', kind: 'Page', where: '' };
    return {
        scope: 'page',
        kind: 'Page',
        where: index < 0 ? '' : `page ${index + 1} of ${pages.length}`,
    };
}

/** The paragraph style a reading names: its name, '' for none, null when the paragraphs differ. */
export function styleName(state: EditorState, reading: ParagraphReading): string | null {
    const s = reading.state!;
    if (s.styleMixed) return null;
    if (!s.style) return '';
    const graph = state.model.publishing?.graph;
    return graph?.styles[s.style - 1]?.id ?? 'its style';
}

/** The header for text: how many paragraphs and their style, from the reading Properties for text
 * shows (paragraph_facts.ts), its fields unread: the shell shows the header before that part
 * loads. */
function textWhere(state: EditorState): string {
    const subject = state.selection.subject;
    const reading = state.model.paragraph;
    if (subject.kind !== 'text' || !reading?.state || reading.document !== state.session.document)
        return '';
    if (!subject.page && reading.target[0] !== 'source') return '';
    const paragraphs = reading.state.paragraphs;
    const count = paragraphs === 1 ? '1 paragraph' : `${paragraphs} paragraphs`;
    const style = styleName(state, reading);
    return style === null ? `${count} · mixed styles` : style ? `${count} · ${style}` : count;
}

export const sameHeader = (a: FrameHeader, b: FrameHeader) =>
    a.scope === b.scope && a.kind === b.kind && a.where === b.where;

/** Whether a row or a section, by its label, answers the words typed in Find a property: each
 * word begins a word of the label, in any order, ignoring case. */
export function matchesFind(label: string, find: string): boolean {
    const words = find.toLowerCase().split(/\s+/).filter(Boolean);
    const own = label.toLowerCase().split(/[^\p{L}\p{N}]+/u);
    return words.every((word) => own.some((w) => w.startsWith(word)));
}
