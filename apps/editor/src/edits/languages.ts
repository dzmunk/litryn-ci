// The Language lists' choices (TEXT_COMPOSITION "Language tags"): every language the release
// knows, each by its name and tag with what it gives (hyphenation, and where lines break only at
// spaces), and in the browser app marked where its pack is held offline
// (apps/editor/browser/service.mjs). Any other tag can still be typed: it finds the patterns its
// lookup finds, or is set unhyphenated and warns.

/** The browser app's offline language packs (apps/editor/browser/start.mjs); absent natively. */
interface OfflineLanguages {
    held(): Promise<{ held: string[]; keepAll: boolean } | null>;
    keepAll(on: boolean): Promise<{ ok: boolean } | null>;
}
declare global {
    interface Window {
        litrynLanguages?: OfflineLanguages;
    }
}

/** A language the Language lists offer (TEXT_COMPOSITION "Language tags"): the tag they write,
 * its name, the hyphenation pack its lookup finds (null for none) and, where its lines break
 * between the words its script's word list finds (TEXT_COMPOSITION "Dictionary line breaking"),
 * `lines: 'dictionary'`. */
export interface ReleaseLanguage {
    readonly tag: string;
    readonly name: string;
    readonly pack: string | null;
    readonly lines?: 'dictionary';
}

/** The release's languages, as the host lists them (the manifest's policies). */
export function releaseLanguages(policies: unknown): readonly ReleaseLanguage[] {
    const rows: unknown = (policies as { languages?: unknown } | null)?.languages;
    if (!Array.isArray(rows)) return [];
    return rows.filter(
        (row: Partial<ReleaseLanguage> | null): row is ReleaseLanguage =>
            typeof row?.tag === 'string' &&
            typeof row.name === 'string' &&
            (row.pack === null || typeof row.pack === 'string'),
    );
}

/** What choosing the language gives, by its name and tag: `German — de · hyphenation`, marked
 * `held offline` where `held` lists its pack. Every language also selects the font's own letter
 * forms for it, which needs no mark. */
export function languageLabel(language: ReleaseLanguage, held: ReadonlySet<string> | null) {
    const marks = [language.pack ? 'hyphenation' : 'no hyphenation'];
    if (language.lines === 'dictionary') marks.push('lines break between words');
    if (language.pack && held?.has(language.pack)) marks.push('held offline');
    return `${language.name} — ${language.tag} · ${marks.join(' · ')}`;
}

/** The packs the browser app holds offline, by tag, or null where every pack is at hand. */
export async function heldLanguages(): Promise<ReadonlySet<string> | null> {
    const answer = await globalThis.window?.litrynLanguages?.held().catch(() => null);
    if (!answer) return null;
    return new Set(answer.held.map((name) => name.replace(/\.hyph$/, '')));
}

/** Whether every language is held offline, or null where that is not the browser app's to do. */
export async function languagesKept(): Promise<boolean | null> {
    const answer = await globalThis.window?.litrynLanguages?.held().catch(() => null);
    return answer ? answer.keepAll : null;
}

/** Holds every language offline (fetching each now), or no longer; false where it could not. */
export async function keepLanguages(on: boolean): Promise<boolean> {
    return (await globalThis.window?.litrynLanguages?.keepAll(on).catch(() => null))?.ok === true;
}
