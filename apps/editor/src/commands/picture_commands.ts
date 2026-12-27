// Insert's pictures in text share the same source edit and history path as other structures.
import * as p from '../edits/picture_source';
import { refusal } from '../messages/say';
import type { Made, Maker } from './text_place';

/** A figure's label, asked before it is made (structure_commands.ts `asking`). */
const label = {
    title: 'Figure',
    label: 'Label for this figure',
    value: 'figure-1',
    action: 'Insert',
};

/** The figures, which ask for their label. */
export const figuresAsking = {
    figure: {
        ...label,
        make: (source: string, from: number, to: number, answer: string): Made => ({
            changes: p.figureChanges(source, from, to, p.imageFiles(source)[0] ?? null, answer),
        }),
    },
    'artwork-figure': {
        ...label,
        check: (source: string) => {
            if (!p.artworkNames(source).length) throw refusal('text.no-artwork');
        },
        make: (source: string, from: number, to: number, answer: string): Made => ({
            changes: p.artworkFigureChanges(source, from, to, p.artworkNames(source)[0]!, answer),
        }),
    },
};

function inlineArtwork(source: string, from: number, to: number): Made {
    const artworks = p.artworkNames(source);
    if (!artworks.length) throw refusal('text.no-artwork');
    return { changes: p.inlineArtworkChanges(source, from, to, artworks[0]) };
}

function inlineImage(source: string, from: number, to: number): Made {
    const files = p.imageFiles(source);
    if (!files.length) throw refusal('text.inline-needs-image');
    return { changes: p.inlineImageChanges(source, from, to, files[0]) };
}

export const pictures: Record<string, Maker> = {
    'inline-artwork': inlineArtwork,
    'inline-shape': (source, from, to) => ({ changes: p.inlineShapeChanges(source, from, to) }),
    'inline-image': inlineImage,
};
