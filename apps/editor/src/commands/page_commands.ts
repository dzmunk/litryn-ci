// The commands Properties' page fields run (LANGUAGE §7): a paginate's page box, and a page
// producer's numbering. Each committed field is one checked source edit and one Undo step,
// refused with a reason the field shows under itself.
import { MOST_COLUMNS, parseLength, typedUnit } from '../edits/pages';
import { refusal, say } from '../messages/say';
import type { FlowField, MarginSlot, PublishingChange } from '../protocol';
import type { EditorState } from '../state/slices';
import { change, refused } from './property_commands';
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

/** A header or footer as Properties writes it (LANGUAGE "Headers and footers"): its owner (empty
 * for the document) and by slot (the value, then first, left, right, rest) none or its text. */
type MarginProperty = { owner: string; field: 'header' | 'footer'; slots: MarginSlot[] };

function setMarginText(context: CommandContext, arg: unknown) {
    const { owner, field, slots } = arg as MarginProperty;
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'margin-text', owner, field, slots },
                live.document,
                live.revision,
            );
        },
        () => say('pages.margin-text'),
    );
}

/** The document's footer as written, by slot, or null where it writes another value. */
function documentFooter(context: CommandContext): MarginSlot[] | null {
    const graph = context.state().model.publishing?.graph;
    const written = graph?.margins.find((m) => m.owner === 'document' && m.field === 'footer');
    if (!written) return [null, null, null, null, null];
    if (written.slots.some((slot) => slot.kind === 'other')) return null;
    return written.slots.map((slot) =>
        slot.kind === 'unset' ? null : slot.kind === 'none' ? 'none' : { text: slot.text },
    );
}

/** Insert › Page Number: the document's footer, `{\page-number}`, or the number at the end of
 * each text of the footer already there (LANGUAGE "Headers and footers"). */
function insertPageNumber(context: CommandContext) {
    const now = documentFooter(context);
    if (!now) return refused(say('pages.margin-text'));
    const slots: MarginSlot[] = now.every((slot) => slot === null)
        ? [{ text: '\\page-number' }, null, null, null, null]
        : now.map((slot) =>
              slot && slot !== 'none'
                  ? { text: slot.text ? `${slot.text} \\page-number` : '\\page-number' }
                  : slot,
          );
    return setMarginText(context, { owner: '', field: 'footer', slots });
}

/** Insert › Header or Footer: the document's, empty where none is written, and its field in
 * Properties takes the keyboard. */
async function insertMarginText(context: CommandContext, field: 'header' | 'footer') {
    const graph = context.state().model.publishing?.graph;
    const written = graph?.margins.some((m) => m.owner === 'document' && m.field === field);
    const outcome = written
        ? undefined
        : await setMarginText(context, {
              owner: '',
              field,
              slots: [{ text: '' }, null, null, null, null],
          });
    context.events.emit('show-document');
    context.events.emit('edit-margin-text', field);
    return outcome;
}

const hasDocument = (state: EditorState): Availability =>
    state.model.publishing?.graph.outcome === 0 || say('pages.margin-text-none');

export const pagePropertySpecs: readonly CommandSpec[] = [
    {
        id: 'page.set-margin-text',
        label: 'Set Header or Footer',
        scope: 'application',
        shows: false,
        run: setMarginText,
    },
    {
        id: 'insert.page-number',
        label: 'Page Number',
        scope: 'application',
        menuTest: 'menu.page-number',
        shows: false,
        available: hasDocument,
        run: insertPageNumber,
    },
    {
        id: 'insert.header',
        label: 'Header',
        scope: 'application',
        menuTest: 'menu.header',
        shows: false,
        available: hasDocument,
        run: (context) => insertMarginText(context, 'header'),
    },
    {
        id: 'insert.footer',
        label: 'Footer',
        scope: 'application',
        menuTest: 'menu.footer',
        shows: false,
        available: hasDocument,
        run: (context) => insertMarginText(context, 'footer'),
    },
    {
        id: 'paginate.set',
        label: 'Set Paginate Property',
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
