// The document's composition as Properties › Composition shows it with nothing selected
// (LANGUAGE §6, TEXT_COMPOSITION "Settings and defaults"): each field's value as the field
// spells it, as last read; a publication alone never changes it.
import { say } from '../../messages/say';
import type { CompositionState } from '../../protocol';
import type { EditorState } from '../../state/slices';

/** A field of the composition, by the name the composition intention takes. */
export type CompositionField =
    | 'align'
    | 'composer'
    | 'language'
    | 'hyphenate'
    | 'word-spacing.min'
    | 'word-spacing.desired'
    | 'word-spacing.max'
    | 'letter-spacing.min'
    | 'letter-spacing.desired'
    | 'letter-spacing.max'
    | 'glyph-scaling.min'
    | 'glyph-scaling.max'
    | 'protrusion'
    | 'scoring.line-penalty'
    | 'scoring.auto-hyphen-penalty'
    | 'protrusion-amounts';

export interface CompositionFacts {
    /** The document and revision the values were read at, `document:revision`. */
    key: string;
    document: string;
    values: Record<CompositionField, string>;
    /** Desired glyph scaling: shown, not set here. */
    glyphDesired: string;
    /** Automatic hyphenation and the paragraph optimizer are available in this engine. */
    hyphenation: boolean;
    optimizer: boolean;
    /** The default language is written in a way only Source edits. */
    languageLocked: boolean;
    /** Why the settings cannot be edited here; empty when they can. */
    refused: string;
}

const percent = (value: string) => value.replace(/%$/, '');

/** Each field's value as its field spells it. */
export function compositionValues(state: CompositionState): Record<CompositionField, string> {
    const range = (name: 'word' | 'letter', r: CompositionState['wordSpacing']) => ({
        [`${name}-spacing.min`]: percent(r.min),
        [`${name}-spacing.desired`]: percent(r.desired),
        [`${name}-spacing.max`]: percent(r.max),
    });
    return {
        align: String(state.alignment),
        composer: state.composer === 'line' ? '1' : '0',
        language: state.language.text,
        hyphenate: state.hyphenation ? '1' : '0',
        ...range('word', state.wordSpacing),
        ...range('letter', state.letterSpacing),
        'glyph-scaling.min': percent(state.glyphScaling.min),
        'glyph-scaling.max': percent(state.glyphScaling.max),
        protrusion: state.protrusion ? '1' : '0',
        'scoring.line-penalty': String(state.scoring[0] ?? ''),
        'scoring.auto-hyphen-penalty': String(state.scoring[1] ?? ''),
        // The list as Source writes it, where this file writes it.
        'protrusion-amounts': state.amountsText ?? '',
    } as Record<CompositionField, string>;
}

/** The composition of the session's document as last read, or null before any reading of it: the
 * last reading stands while the next is read. */
export function compositionFacts(state: EditorState): CompositionFacts | null {
    const read = state.model.composition;
    if (!read || read.document !== state.session.document) return null;
    const key = `${read.document}:${read.revision}`;
    const settings = read.state;
    if (!settings)
        return {
            key,
            document: read.document,
            values: {} as Record<CompositionField, string>,
            glyphDesired: '',
            hyphenation: false,
            optimizer: false,
            languageLocked: true,
            refused: read.refused,
        };
    return {
        key,
        document: read.document,
        values: compositionValues(settings),
        glyphDesired: percent(settings.glyphScaling.desired),
        hyphenation: !!(settings.capabilities & 4),
        optimizer: !!(settings.capabilities & 2),
        languageLocked: !!settings.language.outcome,
        refused: read.refused,
    };
}

/** Why a field cannot be changed now: a locked language comes from the source, and without the
 * paragraph optimizer only the line composer is available. */
export function compositionBarred(facts: CompositionFacts | null, name: CompositionField) {
    if (!facts) return say('properties.reading');
    if (facts.refused) return facts.refused;
    if (name === 'language' && facts.languageLocked) return say('properties.set-in-source');
    return name === 'composer' && !facts.optimizer ? say('properties.no-paragraph-composer') : '';
}

export const sameComposition = (a: CompositionFacts | null, b: CompositionFacts | null) =>
    a === b ||
    (!!a &&
        !!b &&
        a.key === b.key &&
        a.refused === b.refused &&
        JSON.stringify(a.values) === JSON.stringify(b.values));
