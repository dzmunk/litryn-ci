// Insert's pictures in text share the same source edit and history path as other structures.
import * as p from '../edits/picture_source';
import { refusal } from '../messages/say';
import type { Made, Maker } from './text_commands';

function figure(source: string, from: number, to: number): Made {
    const files = p.imageFiles(source);
    const label = window.prompt('Label for this figure', 'figure-1');
    return label === null
        ? null
        : { changes: p.figureChanges(source, from, to, files[0] ?? null, label) };
}

function artworkFigure(source: string, from: number, to: number): Made {
    const artworks = p.artworkNames(source);
    if (!artworks.length) throw refusal('text.no-artwork');
    const label = window.prompt('Label for this figure', 'figure-1');
    return label === null
        ? null
        : { changes: p.artworkFigureChanges(source, from, to, artworks[0], label) };
}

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
    'artwork-figure': artworkFigure,
    'inline-artwork': inlineArtwork,
    'inline-shape': (source, from, to) => ({ changes: p.inlineShapeChanges(source, from, to) }),
    'inline-image': inlineImage,
    figure,
};
