// Help › Report a Problem (EDITOR_APP "Problem reports"): the action log's spans as one action
// file, the format tests/editor_actions.mjs replays, with the exact source the first action
// started from and the document's source now. Loaded when first asked for.
import type { ActionLog } from './action_log';
import { download } from './files_document';

interface ReportedDocument {
    document: string;
    revision: string;
    name: string;
    source: string;
    build: string;
}

/** The report's bytes and file name. */
function problemReport(log: ActionLog, current: ReportedDocument, browserOwned: boolean) {
    const spans = log.spans().filter((span) => span.document === current.document);
    const first = spans[0];
    const file = {
        format: 'litryn-actions',
        version: 1,
        document: { name: current.name },
        source: first?.source ?? current.source,
        revision: first?.revision ?? current.revision,
        actions: spans.flatMap((span) => span.actions),
        end: { revision: current.revision, source: current.source },
        build: current.build,
        route: browserOwned ? 'wasm' : 'native',
        view: { width: innerWidth, height: innerHeight },
    };
    const stamp = new Date().toISOString().slice(0, 19).replace(/[-:]/g, '').replace('T', '-');
    return {
        bytes: new TextEncoder().encode(JSON.stringify(file, null, 1) + '\n'),
        name: `litryn-problem-${stamp}.json`,
    };
}

/** Saves the report as a download; its file name. */
export function saveProblemReport(
    log: ActionLog,
    current: ReportedDocument,
    browserOwned: boolean,
) {
    const report = problemReport(log, current, browserOwned);
    download(report.bytes, report.name);
    return report.name;
}
