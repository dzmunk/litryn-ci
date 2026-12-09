// Page › Add Paginate (PUBLISHING "Paginate and page order"): a paginate with an empty text after the file's last
// declaration, as large as the page the selection is about (the size written only where it is
// not the default A4, 210mm by 297mm), one Undo step; the page's caret then stands in its text.
import { lengthText } from '../edits/pages';
import { say } from '../messages/say';
import type { EditorState, Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';
import { settle } from './settle';
import { showOnPage } from './text_place';

const opened = (state: EditorState): Availability =>
    state.session.document ? true : say('text.insert-needs-document');

/** The options of the new paginate: the chosen page's size where it is not the default. */
function sizeOptions(state: EditorState) {
    const graph = state.model.publishing?.graph;
    const page = graph?.pages.find((p) => p.id === state.selection.page) ?? graph?.pages[0];
    if (!page) return '';
    const options = [
        ['width', lengthText(page.width), '210mm'],
        ['height', lengthText(page.height), '297mm'],
    ]
        .filter(([, value, initial]) => value !== initial)
        .map(([name, value]) => `${name}: ${value}`);
    return options.length ? `(${options.join(', ')})` : '';
}

async function addPaginate(context: CommandContext): Promise<Outcome> {
    const { services } = context;
    const blocked = await settle(services, 'queue');
    if (blocked) return refused(blocked);
    const text = services.source.text();
    // After the last declaration, on a line of its own with a blank line before it.
    const before = !text ? '' : text.endsWith('\n\n') ? '' : text.endsWith('\n') ? '\n' : '\n\n';
    const head = `${before}\\paginate${sizeOptions(context.state())}{\n`;
    const caret = text.length + head.length;
    services.source.edit({ from: text.length, insert: `${head}\n}\n` }, caret, 'input.paginate');
    if (services.onPage()) await showOnPage(context, caret, caret);
    return { kind: 'ok' };
}

export const paginateSpecs: readonly CommandSpec[] = [
    {
        id: 'page-menu.add-paginate',
        label: 'Add Paginate',
        scope: 'application',
        menuTest: 'page-menu.add-paginate',
        enabled: opened,
        run: addPaginate,
    },
];
