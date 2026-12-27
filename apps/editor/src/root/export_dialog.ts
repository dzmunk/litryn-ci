import { EditorView } from '@codemirror/view';
import { focusReturn, trapFocus } from '../ui/kit/dialog';
import { embeddingOffers } from '../ui/dialogs/embedding_licence';
import { loadProblemTexts, problemName } from '../core/problem_names';
import { problemItems } from '../ui/dialogs/export_problems';
import { presentPreflight } from '../ui/dialogs/export_preflight';
import { storyName, type ProofRequest, type PublishingState } from '../protocol';
import type { Proofed } from '../replies';
import { outputFile, outputSigned, reflowableResult, titleOf, type Output } from './export_files';
import { refusal, say, shown } from '../messages/say';
import { writeDisabled } from '../ui/kit/steady';
import { adoptSheet } from '../ui/kit/adopt_sheet';
import exportCss from '../ui/dialogs/export.css?text';
import type { EditorPorts } from '../editor_ports';

adoptSheet(exportCss);

type Ports = Pick<
    EditorPorts,
    | 'commands'
    | 'current'
    | 'view'
    | 'activePane'
    | 'showSource'
    | 'completePages'
    | 'settled'
    | 'upToDate'
    | 'queryProof'
    | 'queryLibraries'
    | 'licenseEmbedding'
    | 'bytes'
    | 'download'
>;
type Publication = {
    sourceKey(): string;
    publicationKey(): string;
    pendingInput(): boolean;
    busy(): Error;
    idle(): boolean;
    state(): {
        key: string;
        graph: PublishingState | null;
        readPublication: string;
        readingGraph: Promise<void> | null;
    };
    read(): Promise<void>;
    story(id: string): void;
    decorations(id: string): void;
};

/** Owns the export controls and the result of the most recent request. */
export class ExportDialog {
    private proofKey = '';
    private proofAttempt = 0;
    private proofBusy = false;
    private asker: (() => void) | null = null;
    private asked: { request: Output; source: string } | null = null;

    constructor(
        private dialog: HTMLDialogElement,
        private ports: Ports,
        private session: Publication,
    ) {
        trapFocus(dialog);
        this.field('export-close').addEventListener('click', () => dialog.close());
        this.field('publishing-proof-show-problems').addEventListener('click', () => {
            this.asked = null;
            this.sync();
            this.dialog.close();
            void ports.commands.run('view.workspace-review');
        });
        this.field('publishing-proof-anyway').addEventListener('click', () => {
            const answer = this.asked;
            this.asked = null;
            this.sync();
            if (dialog.open && answer?.source === this.session.sourceKey())
                void this.proof({ ...answer.request, problems: true });
        });
        this.field('publishing-preflight').addEventListener(
            'click',
            () => void this.proof({ kind: 'preflight' }),
        );
        this.field('publishing-proof-pdf').addEventListener('click', () =>
            this.exportOrAsk({ kind: 'pdf' }),
        );
        // PDF/X-4 for a press, dated now (OUTPUT "PDF/X-4"): a tool setting, not source.
        this.field('publishing-proof-pdfx').addEventListener('click', () =>
            this.exportOrAsk({ kind: 'pdfx', time: Math.floor(Date.now() / 1000) }),
        );
        // Reflowable output (OUTPUT "HTML and EPUB"), titled by the document's name where it
        // has no title of its own, dated now.
        for (const kind of ['epub', 'html'] as const)
            this.field(`publishing-reflowable-${kind}`).addEventListener('click', () =>
                this.exportOrAsk({
                    kind,
                    time: Math.floor(Date.now() / 1000),
                    title: titleOf(this.ports.current?.name ?? ''),
                }),
            );
        this.field('publishing-proof-svg').addEventListener('click', () => {
            this.exportOrAsk({
                kind: 'svg',
                page: Number(this.field<HTMLInputElement>('publishing-proof-page').value) - 1,
            });
        });
    }
    open() {
        if (this.dialog.open) return;
        this.asked = null;
        this.controls();
        this.dialog.showModal();
    }
    private field<T extends HTMLElement = HTMLElement>(id: string) {
        return this.dialog.querySelector<T>('#' + id)!;
    }
    private text(id: string, value: string) {
        const field = this.field(id);
        if (field.textContent !== value) field.textContent = value;
    }
    private identity() {
        return this.session.sourceKey() + ':' + this.session.publicationKey();
    }
    reset() {
        this.asked = null;
        this.proofAttempt++;
        this.proofKey = '';
        this.text('publishing-proof-error', '');
        this.text('publishing-proof-result', '');
        this.field('publishing-preflight-stories').replaceChildren();
    }
    sync() {
        if (this.dialog.open) this.controls();
    }
    private controls() {
        const { key, graph } = this.session.state();
        const { ports } = this;
        const full =
            ports.current?.compositionView === 'Publication' && !ports.current?.selectedStory;
        const proofCurrent = this.identity();
        if (this.proofKey && this.proofKey !== proofCurrent) {
            this.proofKey = '';
            this.text('publishing-proof-result', say('publishing.preflight-stale'));
            this.field('publishing-preflight-stories').replaceChildren();
        }
        // Not disabled while a publication is on its way to the page or the session reads: the
        // proof waits for both. A graph this source refused takes them away.
        writeDisabled(
            this.field<HTMLFieldSetElement>('publishing-proof-controls'),
            (key === this.session.sourceKey() && !!graph && graph.outcome !== 0) ||
                !full ||
                !ports.current?.authorized ||
                this.proofBusy,
        );

        // A confirmation applies only to the problems the user was shown.
        if (this.asked && (this.asked.source !== this.session.sourceKey() || !this.errors().length))
            this.asked = null;
        if (this.field('publishing-proof-problems').hidden !== !this.asked)
            this.field('publishing-proof-problems').hidden = !this.asked;
    }
    // An output's refusal reason or PDF/X-4 warning in the export dialog: its name, and Show in
    // source where it has a place (OUTPUT "PDF/X-4", LANGUAGE "Fonts").
    private reasonRow(
        reason: { code: number; from: number | null; to: number | null },
        detail: string,
    ) {
        const { ports } = this;
        const row = document.createElement('li');
        row.dataset.code = String(reason.code);
        row.textContent = `${problemName({ code: reason.code })}${detail}. `;
        const { from, to } = reason;
        const reported = this.proofKey;
        if (from !== null && to !== null) {
            const button = document.createElement('button');
            button.type = 'button';
            button.textContent = 'Show in source';
            button.addEventListener('click', () => {
                if (reported !== this.identity() || to > ports.view.state.doc.length) {
                    this.text('publishing-proof-error', say('publishing.export-stale'));
                    return;
                }
                ports.showSource(true);
                ports.view.dispatch({
                    selection: { anchor: from, head: to },
                    effects: EditorView.scrollIntoView(from, { y: 'center', x: 'start' }),
                });
                ports.activePane = 'source';
                ports.view.focus();
            });
            row.append(button);
        }
        return row;
    }
    private errors() {
        return (this.ports.current?.problems ?? []).filter((p) => p.code < 4000);
    }
    private exportOrAsk(request: Output) {
        const { ports } = this;
        const listed = this.errors(),
            problems = listed.length;
        if (!problems) return void this.proof(request);
        this.asked = { request, source: this.session.sourceKey() };
        this.text(
            'publishing-proof-problems-text',
            problems === 1
                ? say('publishing.export-problem')
                : say('publishing.export-problems', { count: problems }),
        );
        const key = this.session.sourceKey();
        this.field('publishing-proof-problem-list').replaceChildren(
            ...problemItems(listed, problemName, {
                view: ports.view,
                asked: () => this.session.sourceKey() === key,
                show: () => {
                    this.dialog.close();
                    ports.showSource(true);
                    ports.activePane = 'source';
                },
            }),
        );
        this.sync();
        this.field<HTMLButtonElement>('publishing-proof-show-problems').focus();
    }

    private async proof(request: ProofRequest) {
        const { ports, session } = this;
        const { idle, busy, pendingInput, publicationKey } = session;
        const captured = this.session.sourceKey();
        if (this.proofBusy) return;
        // The control that asked, which the busy state disables: focus returns to it after.
        this.asker = focusReturn(this.dialog);
        const mine = ++this.proofAttempt;
        this.text('publishing-proof-error', '');
        try {
            // Output reads every page: pages left pending are completed first (PUBLISHING), and
            // the proof waits, on the session's own transitions, for that publication to be shown
            // with the session idle and its graph read, the reads its showing starts included:
            // it never refuses for the completion it asked for. A change it did not make refuses.
            await ports.completePages();

            for (let reads = 0, turns = 0; ; ) {
                await ports.settled();
                if (this.session.sourceKey() !== captured)
                    throw refusal('editor.changed-meanwhile');
                if (pendingInput() || ++turns > 64) throw busy();
                const { readingGraph, key, readPublication } = session.state();
                if (readingGraph) await readingGraph;
                else if (key !== captured || readPublication !== publicationKey()) {
                    if (++reads > 3) throw busy();
                    await session.read();
                } else if (idle()) break;
            }
        } catch (error) {
            if (mine === this.proofAttempt) this.text('publishing-proof-error', shown(error));
            return;
        }
        // Request the proof in the same turn as the last readiness check.
        if (mine !== this.proofAttempt) return;
        await this.request(request, mine, captured);
    }
    private async request(request: ProofRequest, mine: number, captured: string) {
        const { ports, session } = this;
        const { idle, busy, pendingInput, publicationKey } = session;
        const { key, graph: activeGraph } = session.state();
        const current = ports.current,
            publication = current?.artifact?.publication;
        try {
            if (
                !current ||
                !publication ||
                !idle() ||
                pendingInput() ||
                !ports.upToDate() ||
                key !== captured ||
                !activeGraph ||
                activeGraph.outcome !== 0
            )
                throw busy();
            this.proofBusy = true;
            this.sync();
            const result = await ports.queryProof(
                request,
                current.document,
                current.revision,
                publication,
            );

            if (mine !== this.proofAttempt || captured !== this.session.sourceKey()) return;
            if (publicationKey() !== publication || !ports.upToDate() || pendingInput())
                throw refusal('publishing.export-changed');
            this.proofKey = this.identity();
            const valid = () => mine === this.proofAttempt && this.proofKey === this.identity();
            if (request.kind === 'preflight') this.preflight(activeGraph, result.preflight!, valid);
            else if (result.proofRefusal?.length)
                await this.refused(request, result.proofRefusal, valid, () => {
                    if (mine === this.proofAttempt && captured === this.session.sourceKey())
                        void this.proof(request);
                });
            else await this.download(request, result, current.name, valid);
        } catch (error) {
            if (mine === this.proofAttempt && captured === this.session.sourceKey())
                this.text('publishing-proof-error', shown(error));
        } finally {
            this.proofBusy = false;
            this.sync();
            this.asker?.();
            this.asker = null;
        }
    }

    private preflight(
        graph: PublishingState,
        report: NonNullable<Proofed['preflight']>,
        valid: () => boolean,
    ) {
        const { ports, session } = this;
        const summary = presentPreflight(
            this.field('publishing-preflight-stories'),
            graph,
            report,
            storyName,
            (target, id) => {
                if (!valid() || !session.idle() || session.pendingInput() || !ports.upToDate()) {
                    this.text('publishing-proof-error', say('publishing.preflight-stale'));
                    return;
                }
                session[target](id);
            },
        );
        this.text('publishing-proof-result', summary);
    }
    private async refused(
        request: Output,
        refused: NonNullable<Proofed['proofRefusal']>,
        valid: () => boolean,
        again: () => void,
    ) {
        const { ports } = this;
        const list = this.field('publishing-preflight-stories');
        const kind = request.kind === 'pdfx' ? 'PDF/X-4' : request.kind.toUpperCase();
        await loadProblemTexts().catch(() => undefined);

        if (!valid()) return;
        list.replaceChildren(...refused.map((reason) => this.reasonRow(reason, '')));
        // A font whose licence forbids embedding: the person may hold one that allows it.
        if (refused.some((reason) => reason.code === 3360))
            void embeddingOffers(
                { ...ports, confirm: (question) => valid() && confirm(question) },
                again,
                (message) => {
                    if (valid()) this.text('publishing-proof-error', message);
                },
            )
                .then((rows) => {
                    if (valid()) list.append(...rows);
                })
                .catch((error) => {
                    if (valid()) this.text('publishing-proof-error', shown(error));
                });
        this.text(
            'publishing-proof-result',
            refused.length === 1
                ? say('publishing.proof-refused-one', { kind })
                : say('publishing.proof-refused', { kind, count: refused.length }),
        );
    }
    private async download(request: Output, result: Proofed, name: string, valid: () => boolean) {
        const { ports } = this;
        const list = this.field('publishing-preflight-stories');
        const bytes = ports.bytes(result.proof!);
        if (!outputSigned(request, bytes))
            throw Error('Unexpected native proof format; no output downloaded.');
        const file = outputFile(request, name);
        ports.download(bytes, file);
        list.replaceChildren();
        if (request.kind === 'epub' || request.kind === 'html') {
            if (valid()) this.text('publishing-proof-result', reflowableResult(result, file));
            return;
        }
        // What PDF/X-4 wrote with a warning, which never refuses: each with its place.
        const warned = (request.kind === 'pdfx' && result.pdfxWarnings) || [];
        if (warned.length) await loadProblemTexts().catch(() => undefined);

        if (!valid()) return;
        for (const warning of warned)
            list.append(this.reasonRow(warning, ` (ICC version ${warning.version})`));
        this.text(
            'publishing-proof-result',
            warned.length === 0
                ? say('publishing.exported', { file })
                : warned.length === 1
                  ? say('publishing.exported-warning', { file })
                  : say('publishing.exported-warnings', { file, count: warned.length }),
        );
    }
}
