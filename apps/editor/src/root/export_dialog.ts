import { focusReturn, trapFocus } from '../ui/kit/dialog';
import { embeddingOffers } from '../ui/dialogs/embedding_licence';
import { heldBack, noRoom } from '../ui/dialogs/export_preflight';
import type { StoryCapacity } from '../ui/pages/story_capacity';
import type { ProofRequest, PublishingState } from '../protocol';
import type { Proofed } from '../replies';
import { type ProblemRows, problemLister, reasonRows } from './export_problems';
import { outputFile, outputSigned, reflowableResult, titleOf, type Output } from './export_files';
import { refusal, say, shown } from '../messages/say';
import { bar } from '../ui/kit/barred';
import { adoptSheet } from '../ui/kit/adopt_sheet';
import exportCss from '../ui/dialogs/export.css?text';
import type { EditorPorts } from '../editor_ports';

adoptSheet(exportCss);

/** What Export needs of the editor. */
export type ExportPorts = Pick<
    EditorPorts,
    | 'commands'
    | 'completePages'
    | 'settled'
    | 'upToDate'
    | 'queryProof'
    | 'queryLibraries'
    | 'licenseEmbedding'
    | 'bytes'
    | 'download'
> &
    ProblemRows['ports'];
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
    /** Whether each story's text has its room, as far as the pages say. */
    capacity(): readonly StoryCapacity[];
    /** Shows a story's last frame, or a page's decorations. */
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
    private shown: ProblemRows;
    /** What lists the problems an export asks about, which it asks about without it too. */
    private lister: ReturnType<typeof problemLister>;

    constructor(
        private dialog: HTMLDialogElement,
        private ports: ExportPorts,
        private session: Publication,
    ) {
        trapFocus(dialog);
        this.shown = { ports, source: () => session.sourceKey(), close: () => dialog.close() };
        this.lister = problemLister(
            this.shown,
            this.field('publishing-proof-problem-list'),
            this.field('export-answer'),
        );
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
        // Each output's button and what it asks for. PDF/X-4 (OUTPUT "PDF/X-4") and reflowable
        // output (OUTPUT "HTML and EPUB") are dated now, a tool setting and not source; the latter
        // takes the document's name where it has no title of its own.
        const time = () => Math.floor(Date.now() / 1000);
        const reflowable = (kind: 'epub' | 'html') => (): Output => ({
            kind,
            time: time(),
            title: titleOf(this.ports.current?.name ?? ''),
        });
        const outputs: Record<string, () => Output> = {
            'publishing-proof-pdf': () => ({ kind: 'pdf' }),
            'publishing-proof-pdfx': () => ({ kind: 'pdfx', time: time() }),
            'publishing-reflowable-epub': reflowable('epub'),
            'publishing-reflowable-html': reflowable('html'),
            'publishing-proof-svg': () => ({
                kind: 'svg',
                page: Number(this.field<HTMLInputElement>('publishing-proof-page').value) - 1,
            }),
        };
        for (const [id, output] of Object.entries(outputs))
            this.field(id).addEventListener('click', () => void this.exportOrAsk(output()));
    }
    open() {
        if (this.dialog.open) return;
        this.asked = null;
        if (this.proofKey !== this.identity()) this.known();
        this.controls();
        this.dialog.showModal();
    }
    /** The stories known to have no room, named as the dialog opens; Preflight reads the rest. */
    private known() {
        const { graph } = this.session.state();
        this.reset();
        if (graph?.outcome !== 0) return;
        if (!this.list(graph, noRoom(graph, this.session.capacity()))) return;
        this.proofKey = this.identity();
        this.text('publishing-proof-result', say('publishing.export-no-room'));
    }
    private field<T extends HTMLElement = HTMLElement>(id: string) {
        return this.dialog.querySelector<T>('#' + id)!;
    }
    private text(id: string, value: string) {
        const field = this.field(id);
        if (field.textContent !== value) field.textContent = value;
    }
    /** Bars the control `id` for the reason `why`, which stands beside it too. */
    private bar(id: string, at: string, why: string) {
        bar(this.field<HTMLButtonElement | HTMLFieldSetElement>(id), why);
        this.text(at, why);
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
        const stopped = key === this.session.sourceKey() && !!graph && graph.outcome !== 0;
        const proofCurrent = this.identity();
        if (this.proofKey && this.proofKey !== proofCurrent) {
            this.proofKey = '';
            this.text('publishing-proof-result', say('publishing.preflight-stale'));
            this.field('publishing-preflight-stories').replaceChildren();
        }
        // Not disabled while a publication is on its way to the page or the session reads: the
        // proof waits for both. A graph this source refused takes them away.
        const why = stopped
            ? 'publishing.pages-stopped'
            : !full
              ? 'publishing.export-whole'
              : graph && !graph.pages.length
                ? 'publishing.export-no-pages'
                : !ports.current?.authorized
                  ? 'editor.trust-first'
                  : this.proofBusy && 'publishing.export-busy';
        this.bar('publishing-proof-controls', 'publishing-proof-why', why ? say(why) : '');
        // Known before it is asked for; what else keeps PDF/X-4 from being made is said when it is.
        const press = !graph?.identity || !!graph.identity.cmykProfile;
        this.bar(
            'publishing-proof-pdfx',
            'publishing-proof-pdfx-why',
            press ? '' : say('publishing.export-no-profile'),
        );

        // A confirmation applies only to the problems the user was shown.
        if (this.asked && (this.asked.source !== this.session.sourceKey() || !this.errors().length))
            this.asked = null;
        if (this.field('publishing-proof-problems').hidden !== !this.asked)
            this.field('publishing-proof-problems').hidden = !this.asked;
    }
    private errors() {
        return (this.ports.current?.problems ?? []).filter((p) => p.code < 4000);
    }
    private async exportOrAsk(request: Output) {
        const source = this.session.sourceKey(),
            list = this.errors().length ? await this.lister() : null;
        const problems = this.errors().length;
        if (!problems) return void this.proof(request);
        if (source !== this.session.sourceKey()) return void this.exportOrAsk(request);
        this.asked = { request, source };
        this.text(
            'publishing-proof-problems-text',
            problems === 1
                ? say('publishing.export-problem')
                : say('publishing.export-problems', { count: problems }),
        );
        this.sync();
        list?.(this.errors());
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
            if (request.kind === 'preflight') this.preflight(activeGraph, result.preflight!);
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

    private preflight(graph: PublishingState, report: NonNullable<Proofed['preflight']>) {
        const { pages, flags } = report;
        if (
            pages !== graph.pages.length ||
            flags.length !== graph.stories.length + graph.instances.length
        )
            throw refusal('publishing.export-changed');
        this.list(graph, flags);
        const held = flags.some((flag) => flag & 3);
        this.text(
            'publishing-proof-result',
            `${say('publishing.preflight', { pages })} ${say(held ? 'publishing.export-no-room' : 'publishing.export-room')}`,
        );
    }
    /** Lists what `flags` say holds the files back, and returns how many rows that makes. */
    private list(graph: PublishingState, flags: readonly number[]) {
        const { ports, session } = this;
        const act = (target: 'story' | 'decorations') => (id: string) => {
            if (
                this.proofKey !== this.identity() ||
                !session.idle() ||
                session.pendingInput() ||
                !ports.upToDate()
            )
                return this.text('publishing-proof-error', say('publishing.preflight-stale'));
            this.dialog.close();
            session[target](id);
        };
        const rows = heldBack(graph, flags, {
            story: act('story'),
            decorations: act('decorations'),
        });
        this.field('publishing-preflight-stories').replaceChildren(...rows);
        return rows.length;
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
        const rows = await reasonRows(this.shown, refused, 'export');

        if (!valid()) return;
        list.replaceChildren(...rows);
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
        const rows = warned.length ? await reasonRows(this.shown, warned) : [];

        if (!valid()) return;
        list.replaceChildren(...rows);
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
