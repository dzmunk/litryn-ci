import { plainName } from './names';

/** The artworks this source declares, first written first, for a figure's picture. */
export function artworkNames(source: string) {
    const names = [...source.matchAll(/\\artwork\(\s*([A-Za-z][A-Za-z0-9_-]*)\s*[,)]/g)].map(
        (match) => match[1],
    );
    return [...new Set(names)].filter((name) => plainName.test(name));
}
