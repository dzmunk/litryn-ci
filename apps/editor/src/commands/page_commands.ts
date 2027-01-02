// The commands Properties' page fields run (LANGUAGE §7): a paginate's page box, a page
// producer's numbering, and the page's decorations. Each committed field is one checked source
// edit and one Undo step, refused with a reason the field shows under itself.
import type { DecorationAction, DecorationField } from '../edits/decoration_changes';
import { MOST_COLUMNS, parseLength, typedUnit } from '../edits/pages';
import { Refusal, refusal, say } from '../messages/say';
import type { FlowField, PublishingChange } from '../protocol';
import type { EditorState } from '../state/slices';
import { loadPart } from '../state/code_parts';
import { change, currentGraph, refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';

/** A paginate field as Properties writes it: a length spelled with its unit, the named paper
 * (`0` for none, `1` to `8`), a number of columns, or `true`/`false` for column balance. */
type PaginateProperty = { paginate: string; field: FlowField; value: string };

/** The planner's change for a field's text, or why the text is refused. */
function paginateChange({ paginate, field, value }: PaginateProperty): PublishingChange | string {
    const base = { kind: 'flow-set', flow: paginate, field } as const;
    if (field === 'size') {
        const paper = Number(value);
        return Number.isInteger(paper) && paper >= 0 && paper <= 8
            ? { ...base, columns: paper }
            : say('pages.choose-paper');
    }
    if (field === 'columns') {
        const columns = Number(value);
        return /^\d+$/.test(value.trim()) && columns >= 1 && columns <= MOST_COLUMNS
            ? { ...base, columns }
            : say('pages.columns');
    }
    if (field === 'column-balance') return { ...base, balance: value === 'true' };
    const length = parseLength(value);
    if (typeof length === 'string') return length;
    const unit = typedUnit(value);
    return unit ? { ...base, value: length, unit } : { ...base, value: length };
}

function setPaginate(context: CommandContext, arg: unknown) {
    const planned = paginateChange(arg as PaginateProperty);
    if (typeof planned === 'string') return refused(planned);
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(planned, live.document, live.revision);
        },
        // A book's other file, or a refusal that names its problem, says so itself.
        () => say('pages.paginate-refused'),
    );
}

/** A producer's numbering (`numbering:`) or start (`start:`) as Properties writes it. */
type NumberingProperty = { owner: string; field: 'numbering' | 'start'; value: string };

function setNumbering(context: CommandContext, arg: unknown) {
    const { owner, field, value } = arg as NumberingProperty;
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'page-numbering', owner, field, value },
                live.document,
                live.revision,
            );
        },
        // Another file's paginate or page in a book (LANGUAGE §7) says so itself.
        () => say('pages.numbering-format', { n: '{n}' }),
    );
}

// Headers and footers as Insert and Properties write them, a part of their own: the first view
// draws only Insert's labels and the section's header.
const margins = () => loadPart(() => import('./margin_text_commands'));

const hasDocument = (state: EditorState): Availability =>
    state.model.publishing?.graph.outcome === 0 || say('pages.margin-text-none');

/** A page's decorations as Properties asks them changed: planned on the graph of the document
 * the page was read in. */
type DecorationAsk = { document: string; page: string; artwork: string } & (
    | { action: DecorationAction }
    | { action: 'field'; field: DecorationField }
);

function decorate(context: CommandContext, arg: unknown) {
    const asked = arg as DecorationAsk;
    const { session } = context.services;
    return change(context, async () => {
        // A list is rewritten whole: planned on what the source now says.
        const graph = await currentGraph(context, asked.document);
        const { decorationChange, decorationFieldChange } = await loadPart(
            () => import('../edits/decoration_changes'),
        );
        const planned =
            asked.action === 'field'
                ? decorationFieldChange(graph, asked.field)
                : decorationChange(graph, asked.page, asked.action, asked.artwork);
        if (typeof planned === 'string') throw new Refusal(planned);
        const live = session.current!;
        await session.changePublishing(planned, live.document, live.revision);
    });
}

export const pagePropertySpecs: readonly CommandSpec[] = [
    {
        id: 'page.set-margin-text',
        label: 'Set Header or Footer',
        scope: 'application',
        shows: false,
        run: (context, arg) => margins().then((m) => m.setMarginText(context, arg)),
    },
    {
        id: 'page.type-margin',
        label: 'Type in Header or Footer',
        scope: 'application',
        shows: false,
        run: (context, arg) => margins().then((m) => m.typeMarginText(context, arg)),
    },
    {
        id: 'insert.page-number',
        label: 'Page Number',
        scope: 'application',
        menuTest: 'menu.page-number',
        shows: false,
        available: hasDocument,
        run: (context) => margins().then((m) => m.insertPageNumber(context)),
    },
    {
        id: 'insert.header',
        label: 'Header',
        scope: 'application',
        menuTest: 'menu.header',
        shows: false,
        available: hasDocument,
        run: (context) => margins().then((m) => m.insertMarginText(context, 'header')),
    },
    {
        id: 'insert.footer',
        label: 'Footer',
        scope: 'application',
        menuTest: 'menu.footer',
        shows: false,
        available: hasDocument,
        run: (context) => margins().then((m) => m.insertMarginText(context, 'footer')),
    },
    {
        id: 'page.decorate',
        label: 'Change Decorations',
        scope: 'application',
        shows: false,
        run: decorate,
    },
    {
        id: 'paginate.set',
        label: 'Set Text Flow Property',
        scope: 'application',
        shows: false,
        run: setPaginate,
    },
    {
        id: 'page.set-numbering',
        label: 'Set Page Numbering',
        scope: 'application',
        shows: false,
        run: setNumbering,
    },
];
