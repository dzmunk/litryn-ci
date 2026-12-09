// The session's facts into the store (docs/EDITOR_APP.md "One state owner"): the shell's
// coalesced status pass copies what the session and publication services have published into the
// session and publication slices. Typing writes nothing here per key: the status pass runs once per
// task, after acknowledgement.
import type { PublicationState, SessionState } from '../state/slices';
import type { Writer } from '../state/store';
import { catalogueFamilies } from '../edits/fonts';
import { releaseLanguages } from '../edits/languages';
import type { PublicationService } from './publication';
import type { SessionService } from './session';

type Read = Pick<
    SessionService,
    'current' | 'pending' | 'busy' | 'connection' | 'historyWaiting' | 'disconnected'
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

export function createStoreMirror(
    session: Writer<SessionState>,
    publication: Writer<PublicationState>,
) {
    let history: SessionState['history'] = { cursor: 0, steps: 0, truncated: 0 };
    let problems: SessionState['problems'] = { errors: 0, warnings: 0 };
    const release = releaseLists();
    return function mirror(
        ports: Read,
        publicationService: Pick<PublicationService, 'upToDate'>,
        composing: boolean,
    ) {
        const current = ports.current;
        const connection = ports.connection;
        session.set({
            connection,
            saveAs: connection === 'connected' && typeof window.showSaveFilePicker === 'function',
            pending: ports.pending.length,
            busy: ports.busy,
            historyWaiting: ports.historyWaiting,
            composing,
            disconnected: ports.disconnected,
        });
        if (!current) return;
        if (
            history.cursor !== current.cursor ||
            history.steps !== current.steps ||
            history.truncated !== current.truncated
        )
            history = {
                cursor: current.cursor,
                steps: current.steps,
                truncated: current.truncated,
            };
        const warnings = (current.problems ?? []).filter((p) => p.code >= 4000).length;
        const errors = (current.problems?.length ?? 0) - warnings;
        if (problems.errors !== errors || problems.warnings !== warnings)
            problems = { errors, warnings };
        session.set({
            document: current.document,
            revision: current.revision,
            name: current.name,
            saved: current.saved,
            exported: current.exported,
            trusted: current.trusted,
            encoding: `UTF-8${current.bom ? ' BOM' : ''} · inserted ${current.eol}`,
            kind: current.compositionView || 'Publication',
            phase: current.phase,
            history,
            problems,
            ...release(current.policies),
        });
        publication.set({
            id: current.artifact?.publication ?? null,
            generation: current.artifact?.generation ?? null,
            revision: current.artifact?.revision ?? null,
            current: publicationService.upToDate(),
        });
    };
}
