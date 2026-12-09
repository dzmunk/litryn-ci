import { codeChanges } from './code_source';
import { headingChanges } from './heading_source';
import {
    imageFiles,
    figureChanges,
    artworkFigureChanges,
    artworkNames,
    inlineArtworkChanges,
    inlineImageChanges,
    linkChanges,
    listChanges,
    contentsChanges,
    endnoteChanges,
    endnotesChanges,
    equationChanges,
    mathChanges,
    footnoteChanges,
    quoteChanges,
    referenceChanges,
    tabChanges,
    tableChanges,
    cellRotationChanges,
    discretionaryHyphenChanges,
} from './vocabulary_source';
import { openSearchPanel } from '@codemirror/search';
import { EditorView } from '@codemirror/view';
import { $ } from './dom';
import type { EditorPorts } from './editor_ports';

// Owns .
// Foreign access is restricted to these explicit application ports.
export function createActions(
    ports: Pick<
        EditorPorts,
        | 'continuation'
        | 'message'
        | 'sourceComposition'
        | 'frame'
        | 'interruptContinuation'
        | 'selectionCommand'
        | 'selectionKey'
        | 'formatKey'
        | 'formats'
        | 'command'
        | 'refreshFormats'
        | 'querying'
        | 'queryWaiters'
        | 'current'
        | 'upToDate'
        | 'view'
        | 'post'
        | 'pending'
        | 'mode'
        | 'activePane'
        | 'retire'
        | 'scheduleRender'
        | 'status'
        | 'pump'
        | 'sourceBarrier'
        | 'refreshTypography'
        | 'beginTypographyAction'
        | 'typographyKey'
        | 'typographyState'
        | 'positionTypography'
        | 'focusEditor'
        | 'replaceDocument'
        | 'newDocumentCaret'
        | 'busy'
        | 'save'
        | 'recovery'
        | 'connect'
        | 'wantedRender'
        | 'openDependencies'
        | 'fitWidth'
        | 'applyZoom'
    >,
): Pick<EditorPorts, 'dispatch'> {
    async function dispatch(name: string) {
        const typographyFeedback =
            name === 'typography-source' ? ports.beginTypographyAction() : null;
        if (
            (name === 'typography' ||
                name === 'typography-source' ||
                name.startsWith('heading-')) &&
            ports.continuation.active
        ) {
            const refusal =
                'Wait for accepted document input to finish before changing layout or settings.';
            ports.message(refusal);
            typographyFeedback?.(refusal);
            return;
        }
        if (
            ports.sourceComposition ||
            ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
        ) {
            const refusal = 'Finish or cancel composition before application commands.';
            ports.message(refusal);
            typographyFeedback?.(refusal);
            return;
        }
        ports.interruptContinuation('An application command interrupted pending typing.');
        if (
            [
                'list',
                'numbered-list',
                'quote',
                'contents',
                'table-contents',
                'figure-contents',
                'footnote',
                'endnote',
                'endnotes',
                'math',
                'equation',
                'link',
                'reference',
                'page-reference',
                'tab',
                'discretionary-hyphen',
                'figure',
                'artwork-figure',
                'inline-artwork',
                'inline-image',
                'table',
                'cell-rotation',
            ].includes(name)
        ) {
            if (
                ports.activePane !== 'source' ||
                ports.busy ||
                ports.pending.length ||
                !ports.current
            ) {
                ports.message('Work in Source and finish pending work before inserting structure.');
                return;
            }
            const selection = ports.view.state.selection.main;
            const source = ports.view.state.doc.toString();
            try {
                let changes;
                let caret: number | undefined;
                if (name === 'footnote') {
                    ({ changes, caret } = footnoteChanges(source, selection.from, selection.to));
                } else if (name === 'endnote') {
                    ({ changes, caret } = endnoteChanges(source, selection.from, selection.to));
                } else if (name === 'math') {
                    ({ changes, caret } = mathChanges(source, selection.from, selection.to));
                } else if (name === 'equation') {
                    ({ changes, caret } = equationChanges(source, selection.from, selection.to));
                } else if (name === 'endnotes') {
                    changes = endnotesChanges(source, selection.from, selection.to);
                } else if (name === 'list' || name === 'numbered-list') {
                    changes = listChanges(
                        source,
                        selection.from,
                        selection.to,
                        name === 'numbered-list',
                    );
                } else if (name === 'quote') {
                    changes = quoteChanges(source, selection.from, selection.to);
                } else if (
                    name === 'contents' ||
                    name === 'table-contents' ||
                    name === 'figure-contents'
                ) {
                    changes = contentsChanges(
                        source,
                        selection.from,
                        selection.to,
                        name === 'table-contents'
                            ? 'tables'
                            : name === 'figure-contents'
                              ? 'figures'
                              : 'headings',
                    );
                } else if (name === 'link') {
                    const url = window.prompt('Link address');
                    if (url === null) return;
                    changes = linkChanges(source, selection.from, selection.to, url);
                } else if (name === 'tab') {
                    changes = tabChanges(source, selection.from, selection.to);
                } else if (name === 'table') {
                    const size = window.prompt('Columns x rows', '3 x 3');
                    if (size === null) return;
                    changes = tableChanges(source, selection.from, selection.to, size);
                } else if (name === 'cell-rotation') {
                    const angle = window.prompt(
                        'Turn the cell by 0, 90, 180 or 270 degrees, counter-clockwise',
                        '90',
                    );
                    if (angle === null) return;
                    changes = cellRotationChanges(source, selection.from, selection.to, angle);
                } else if (name === 'discretionary-hyphen') {
                    changes = discretionaryHyphenChanges(source, selection.from, selection.to);
                } else if (name === 'reference' || name === 'page-reference') {
                    const target = window.prompt(
                        name === 'reference' ? 'Label to reference' : 'Label whose page to show',
                    );
                    if (target === null) return;
                    changes = referenceChanges(
                        source,
                        selection.from,
                        selection.to,
                        target,
                        name === 'page-reference',
                    );
                } else if (name === 'artwork-figure') {
                    const artworks = artworkNames(source);
                    if (!artworks.length)
                        throw Error('Declare an \\artwork first, then add a figure that shows it.');
                    const target = window.prompt('Label for this figure', 'figure-1');
                    if (target === null) return;
                    changes = artworkFigureChanges(
                        source,
                        selection.from,
                        selection.to,
                        artworks[0],
                        target,
                    );
                } else if (name === 'inline-artwork') {
                    const artworks = artworkNames(source);
                    if (!artworks.length)
                        throw Error('Declare an \\artwork first, then show it in text.');
                    changes = inlineArtworkChanges(
                        source,
                        selection.from,
                        selection.to,
                        artworks[0],
                    );
                } else if (name === 'inline-image') {
                    const files = imageFiles(source);
                    if (!files.length)
                        throw Error(
                            'Place a PNG, JPEG, PDF or SVG with the image tool first, then show it in text.',
                        );
                    changes = inlineImageChanges(source, selection.from, selection.to, files[0]);
                } else {
                    const files = imageFiles(source);
                    if (!files.length)
                        throw Error(
                            'Place a PNG, JPEG, TIFF, PDF or SVG with the image tool first, then add a figure.',
                        );
                    const target = window.prompt('Label for this figure', 'figure-1');
                    if (target === null) return;
                    changes = figureChanges(source, selection.from, selection.to, files[0], target);
                }
                ports.view.dispatch(
                    caret === undefined
                        ? { changes, userEvent: 'input.vocabulary' }
                        : { changes, selection: { anchor: caret }, userEvent: 'input.vocabulary' },
                );
                ports.view.focus();
            } catch (error) {
                ports.message(String(error));
            }
            return;
        }
        if (name === 'code') {
            if (
                ports.activePane !== 'source' ||
                ports.busy ||
                ports.pending.length ||
                !ports.current
            ) {
                ports.message('Select source text and finish pending work before marking code.');
                return;
            }
            const selection = ports.view.state.selection.main;
            try {
                const changes = codeChanges(
                    ports.view.state.doc.toString(),
                    selection.from,
                    selection.to,
                );
                ports.view.dispatch({ changes, userEvent: 'input.code' });
                ports.view.focus();
            } catch (error) {
                ports.message(String(error));
            }
            return;
        }
        if (/^heading-[123]$/.test(name)) {
            if (
                ports.activePane !== 'source' ||
                ports.busy ||
                ports.pending.length ||
                !ports.current
            ) {
                ports.message(
                    'Select source text and finish pending work before inserting or changing a heading.',
                );
                return;
            }
            if (ports.current.preview !== 'current') {
                ports.message(
                    'Repair the document before inserting a native heading. Source editing remains available.',
                );
                return;
            }
            const selection = ports.view.state.selection.main;
            try {
                const changes = headingChanges(
                    ports.view.state.doc.toString(),
                    selection.from,
                    selection.to,
                    Number(name.slice(-1)),
                );
                ports.view.dispatch({ changes, userEvent: 'input.heading' });
                ports.view.focus();
            } catch (error) {
                ports.message(String(error));
            }
            return;
        }
        if (name === 'bold' || name === 'italic' || name === 'strike') {
            const selection = ports.selectionCommand(),
                wrapper = name === 'bold' ? 0 : name === 'italic' ? 1 : 2;
            if (!selection || ports.selectionKey() !== ports.formatKey) {
                ports.message('Select current text and wait for its native formatting capability.');
                return;
            }
            const f = ports.formats[wrapper],
                state = f.state === 2 ? 0 : 1;
            if (state ? !f.on : !f.off) {
                ports.message(
                    `This selection cannot be formatted (native reason ${f.reason}). Edit its source instead.`,
                );
                return;
            }
            await ports.command('format', { ...selection, wrapper, state });
            ports.formatKey = '';
            void ports.refreshFormats();
            return;
        }
        if (name === 'superscript' || name === 'subscript') {
            // Edit → Superscript, Subscript (LANGUAGE_12 §12): the selection's state asked once, then
            // the script made or removed by the same native planner as Bold.
            while (ports.querying)
                await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
            const selection = ports.selectionCommand(),
                wrapper = name === 'superscript' ? 3 : 4,
                key = ports.selectionKey();
            if (!selection || !ports.current || !key || ports.busy || ports.pending.length) {
                ports.message(
                    'Select current text, and let pending work finish, to make it a superscript or subscript.',
                );
                return;
            }
            ports.querying = true;
            let result;
            try {
                result = await ports.post('format-state', {
                    document: ports.current.document,
                    revision: ports.current.revision,
                    kind: 'format',
                    ...selection,
                    wrapper,
                    state: 1,
                });
            } finally {
                ports.querying = false;
                ports.status();
                ports.queryWaiters.splice(0).forEach((resolve) => resolve());
                void ports.pump();
            }
            if (key !== ports.selectionKey()) return;
            const f = result.status ? null : result.format,
                state = f && f.state === 2 ? 0 : 1;
            if (!f || (state ? !f.on : !f.off)) {
                ports.message(
                    `This selection cannot be made a ${name} (native reason ${f ? f.reason : result.status}): a script holds no other, and generated text has no source. Edit its source instead.`,
                );
                return;
            }
            await ports.command('format', { ...selection, wrapper, state });
            ports.formatKey = '';
            void ports.refreshFormats();
            return;
        }
        if (name === 'reveal-source' || name === 'reveal-document') {
            while (ports.querying)
                await new Promise<void>((resolve) => ports.queryWaiters.push(resolve));
            if (!ports.current || !ports.upToDate()) {
                ports.message(
                    'Wait for current source and native pages before revealing a location.',
                );
                return;
            }
            const visual = name === 'reveal-source',
                p = ports.frame.contentWindow?.litrynPreview;
            const editTarget = visual ? p?.commandSelection(p.publication) : null;
            const component = visual && !editTarget;
            const target = visual
                ? editTarget || p?.inspectionSelection(p.publication)
                : Array(10).fill('0');
            if (!target) {
                ports.message(
                    'Select an admitted native location. This inspected material has no proved editable source range.',
                );
                return;
            }
            const selected = ports.view.state.selection.main,
                documentId = ports.current.document,
                revision = ports.current.revision;
            ports.formatKey = '';
            document
                .querySelectorAll<HTMLButtonElement>(
                    '[data-command=bold],[data-command=italic],[data-command=strike]',
                )
                .forEach((b) => (b.disabled = true));
            ports.message('Resolving exact native location…');
            ports.querying = true;
            try {
                const result = await ports.post('reveal', {
                    document: documentId,
                    revision,
                    kind: 'format',
                    visual,
                    component,
                    target,
                    from: selected.from,
                    to: selected.to,
                    wrapper: 0,
                    state: 0,
                });
                if (
                    ports.current.document !== documentId ||
                    ports.current.revision !== revision ||
                    ports.pending.length ||
                    ports.sourceComposition
                )
                    return;
                if (result.status || !result.postSelection) {
                    ports.message(
                        'No unique exact mapping exists for this selection. Syntax, generated material and ambiguous native placements may have no document caret.',
                    );
                    return;
                }
                if (visual) {
                    ports.mode('split');
                    ports.view.dispatch({
                        selection: {
                            anchor: result.postSelection.from,
                            head: result.postSelection.to,
                        },
                        effects: EditorView.scrollIntoView(result.postSelection.from, {
                            y: 'nearest',
                        }),
                    });
                    ports.view.focus();
                    ports.activePane = 'source';
                } else if (result.reveal && p && p.identity.publication === result.reveal[4]) {
                    ports.mode('split');
                    ports.activePane = 'document';
                    if (
                        !p.revealSelection(
                            p.publication,
                            ...(result.reveal.slice(7) as [string, string, string]),
                        )
                    ) {
                        throw Error('Native mapping retired before reveal.');
                    }
                }
                ports.message(
                    component
                        ? 'Generating invocation revealed; this is not a visual edit selection.'
                        : 'Exact current source/document location revealed.',
                );
            } catch (error) {
                ports.message(String(error));
            } finally {
                ports.querying = false;
                for (const resolve of ports.queryWaiters.splice(0)) resolve();
                ports.status();
                void ports.refreshFormats();
                void ports.pump();
            }
            return;
        }
        if (name === 'typography-source') {
            try {
                await ports.sourceBarrier();
                await ports.refreshTypography();
                if (
                    !ports.current ||
                    ports.typographyKey !== ports.current.document + ':' + ports.current.revision
                )
                    throw Error('Wait for current native settings before revealing source.');
                const state = ports.typographyState,
                    index =
                        state?.origins.findIndex((_, i) => !!(state.revealable & (1 << i))) ?? -1;
                const origin =
                    state?.language.outcome && state.language.revealable
                        ? state.language
                        : index >= 0
                          ? state!.origins[index]
                          : null;
                ports.mode('split');
                if (origin)
                    ports.view.dispatch({
                        selection: { anchor: origin.from, head: origin.to },
                        effects: EditorView.scrollIntoView(origin.from, { y: 'nearest' }),
                    });
                ports.activePane = 'source';
                ports.view.focus();
            } catch (error) {
                typographyFeedback!(String(error));
            }
            return;
        }
        if (name === 'typography') {
            $('typography-panel').hidden = !$('typography-panel').hidden;
            document
                .querySelector('[aria-controls=typography-panel]')
                ?.setAttribute('aria-expanded', String(!$('typography-panel').hidden));
            if (!$('typography-panel').hidden) {
                ports.positionTypography();
                await ports.refreshTypography();
                $('composition-alignment').focus();
            } else ports.focusEditor();
            return;
        }
        if (name === 'examples') {
            $<HTMLDialogElement>('examples').showModal();
            return;
        }
        if (name === 'close-examples') {
            $<HTMLDialogElement>('examples').close();
            return;
        }
        if (name === 'undo' || name === 'redo') {
            await ports.command(name);
            return;
        }
        if (name === 'new') {
            $<HTMLDialogElement>('new-publication').showModal();
            return;
        }
        if (name === 'close-new') {
            $<HTMLDialogElement>('new-publication').close();
            return;
        }
        if (name === 'new-publication') {
            $<HTMLDialogElement>('new-publication').close();
            const previous = ports.current?.document;
            ports.newDocumentCaret = true;
            await ports.replaceDocument('new', {});
            // A new document opens on the canvas, where its story has a caret.
            if (ports.current && ports.current.document !== previous) ports.mode('document');
            return;
        }
        if (name === 'show-source') {
            ports.mode('source');
            return;
        }
        if (name === 'open') {
            $<HTMLInputElement>('open-file').click();
            return;
        }
        if (name === 'save' || name === 'download' || name === 'save-project') {
            await ports.save(name !== 'save', name === 'save-project');
            return;
        }
        if (name === 'recovery') {
            ports.recovery();
            return;
        }
        if (name === 'reconnect' || name === 'takeover') {
            if (ports.view) {
                ports.message('Download the retained draft before reloading to reconnect.');
                return;
            }
            await ports.connect(name === 'takeover');
            return;
        }
        if (name === 'find') {
            if ($('workspace').dataset.mode === 'document') ports.mode('source');
            ports.view.focus();
            openSearchPanel(ports.view);
            return;
        }
        if (name === 'trust') {
            await ports.command('trust');
            return;
        }
        if (name === 'dependencies') {
            ports.openDependencies();
            return;
        }
        if (name === 'render') {
            ports.wantedRender = true;
            await ports.pump();
            return;
        }
        if (name === 'problems') {
            $('problems').hidden = !$('problems').hidden;
            return;
        }
        if (name === 'about') {
            $<HTMLDialogElement>('about').showModal();
            return;
        }
        if (name === 'close-about') {
            $<HTMLDialogElement>('about').close();
            return;
        }
        if (name === 'fit') {
            ports.fitWidth = true;
            ports.applyZoom(ports.frame, true);
            ports.focusEditor();
            return;
        }
        ports.message(
            'This native selection command is not connected yet. Source remains editable.',
        );
    }
    return { dispatch };
}
