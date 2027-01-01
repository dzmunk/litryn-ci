// Licences to embed restricted fonts (LANGUAGE "Fonts"): the person's, never the document's. A
// font file whose licence (OS/2 fsType) forbids embedding is admitted in PDF and SVG output when
// the person says they hold a licence that allows it, for that file's exact bytes (its SHA-256).
// Like evaluation trust, the decision is the host's: it is kept in this browser's storage, on this
// computer, given to the engine at every connection (operation 108) and withdrawable; never in
// source, history, a project or recovery.

import { browserStorage } from './preferences';

const KEY = 'litryn-embedding-licensed';
const DIGEST = /^[0-9a-f]{64}$/;

/** The licensed files' SHA-256s, each once, as kept. */
export function loadLicences(storage: Pick<Storage, 'getItem'> | null): string[] {
    try {
        const kept: unknown = JSON.parse(storage?.getItem(KEY) ?? '[]');
        return Array.isArray(kept)
            ? [...new Set(kept.filter((d): d is string => typeof d === 'string' && DIGEST.test(d)))]
            : [];
    } catch {
        return [];
    }
}

/** Keeps the list; without storage it lasts until the tab closes, as the engine holds it. */
function saveLicences(storage: Pick<Storage, 'setItem'> | null, digests: readonly string[]) {
    try {
        storage?.setItem(KEY, JSON.stringify([...new Set(digests)]));
    } catch {
        /* The engine still holds it for this tab. */
    }
}

/** Gives the engine the whole list (operation 108) and keeps it: at every connection, the
 * engine holds the person's licences anew, the host's as trust is. */
export async function licenseEmbedding(
    s: { deps: { post(route: string, body: Record<string, unknown>): Promise<unknown> } },
    digests: readonly string[],
) {
    await s.deps.post('embedding-licensed', { digests: [...digests] });
    saveLicences(browserStorage(), digests);
}

/** What the person asserts before a restricted font's embedding is licensed. */
