// The session's facts into the store (docs/EDITOR_APP.md "One state owner"): the shell's
// coalesced status pass copies what the session and publication services have published into the
// session and publication slices. What source commitment decides (the history, Undo and Redo, the
// work in flight) is copied at once on every request (`commit`), never waiting for a page's
// installation; the rest once per status pass.
import type { PublicationState, SessionState } from '../state/slices';
import type { Writer } from '../state/store';
import { standing } from '../state/standing';
import { catalogueFamilies } from '../edits/fonts';
import { releaseLanguages } from '../edits/languages';
import type { PublicationService } from './publication';
import type { SessionService } from './session';

type Read = Pick<
    SessionService,
    'current' | 'host' | 'pending' | 'busy' | 'connection' | 'historyWaiting' | 'disconnected'
>;

/** The list as it was where it is unchanged, so its watchers see no change. */
const same = <T>(was: readonly T[], now: readonly T[]) =>
    JSON.stringify(was) === JSON.stringify(now) ? was : now;

/** The release's languages and catalogue families from the host's policies, each list as it was
 * where it is unchanged. */
function releaseLists() {
    let languages: SessionState['languages'] = [];
    let catalogue: SessionState['catalogue'] = [];
    return (policies: unknown) => ({
        languages: (languages = same(languages, releaseLanguages(policies))),
        catalogue: (catalogue = same(catalogue, catalogueFamilies(policies))),
    });
}

/** The history as the store holds it: the one it holds where unchanged, so its watchers see no
 * change. */
function historyOf(was: SessionState['history'], current: Read['current']) {
    if (
        !current ||
        (was.cursor === current.cursor &&
            was.steps === current.steps &&
            was.truncated === current.truncated)
    )
        return was;
    return { cursor: current.cursor, steps: current.steps, truncated: current.truncated };
}

export function createStoreMirror(
    session: Writer<SessionState>,
    publication: Writer<PublicationState>,
) {
    let history: SessionState['history'] = { cursor: 0, steps: 0, truncated: 0 };
    let problems: SessionState['problems'] = { errors: 0, warnings: 0 };
    const release = releaseLists();
    /** The facts commitment decides: the work in flight and the history. */
    function commit(ports: Read, composing: boolean) {
        history = historyOf(history, ports.current);
        session.set({
            connection: ports.connection,
            pending: ports.pending.length,
            busy: ports.busy,
            historyWaiting: ports.historyWaiting,
            composing,
            disconnected: ports.disconnected,
            history,
        });
    }
    function mirror(
        ports: Read,
        publicationService: Pick<PublicationService, 'upToDate'>,
        composing: boolean,
    ) {
        commit(ports, composing);
        const current = ports.current;
        session.set({
            saveAs:
                ports.connection === 'connected' && typeof window.showSaveFilePicker === 'function',
        });
        if (!current) return;
        const warnings = (current.problems ?? []).filter((p) => p.code >= 4000).length;
        const errors = (current.problems?.length ?? 0) - warnings;
        if (problems.errors !== errors || problems.warnings !== warnings)
            problems = { errors, warnings };
        session.set({
            document: current.document,
            revision: current.revision,
            name: current.name,
            standing: standing(current),
            trusted: current.trusted,
            encoding: `UTF-8${current.bom ? ' BOM' : ''} · inserted ${current.eol}`,
            kind: current.compositionView || 'Publication',
            phase: current.phase,
            problems,
            ...release(ports.host?.policies),
        });
        publication.set({
            id: current.artifact?.publication ?? null,
            generation: current.artifact?.generation ?? null,
            revision: current.artifact?.revision ?? null,
            current: publicationService.upToDate(),
        });
    }
    return Object.assign(mirror, { commit });
}
