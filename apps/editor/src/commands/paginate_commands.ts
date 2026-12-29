// Page › Add Text Flow (PUBLISHING "Paginate and page order"): a paginate with an empty text after the file's last
// declaration, as large as the page the selection is about (the size written only where it is
// not the one a paginate writing none takes, `\document`'s else A4, as the engine resolves it),
// one Undo step; the page's caret then stands in its text.
import { lengthTexts } from '../edits/pages';
import { say } from '../messages/say';
import type { EditorState, Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';
import { settle } from './settle';
import { showOnPage } from './text_place';

const opened = (state: EditorState): Availability =>
    state.session.document ? true : say('text.insert-needs-document');

/** The options of the new paginate: the chosen page's size where it is not the one the paginate
 * would take without them. */
function sizeOptions(state: EditorState) {
    const graph = state.model.publishing?.graph;
    const page = graph?.pages.find((p) => p.id === state.selection.page) ?? graph?.pages[0];
    if (!page) return '';
    const taken = graph?.pageSize;
    const sides = ['width', 'height'] as const;
    const texts = lengthTexts([page.width, page.height, taken?.width, taken?.height]);
    const options = sides
        .map((name, i) => ({ name, value: texts[i], initial: texts[i + sides.length] }))
        .filter(({ value, initial }) => value !== initial)
        .map(({ name, value }) => `${name}: ${value}`);
    return options.length ? `(${options.join(', ')})` : '';
}

async function addPaginate(context: CommandContext): Promise<Outcome> {
    const { services } = context;
    const blocked = await settle(services, 'queue');
    if (blocked) return refused(blocked);
    const page = services.onPage() || !services.sourceOpen();
    const text = services.source.text();
    // After the last declaration, on a line of its own with a blank line before it.
    const before = !text ? '' : text.endsWith('\n\n') ? '' : text.endsWith('\n') ? '\n' : '\n\n';
    const head = `${before}\\paginate${sizeOptions(context.state())}{`;
    // The empty body's page stop is at the opening brace's end. In Source put the
    // caret on the blank line inside the braces, where typing on the page writes too.
    const start = text.length + head.length;
    services.source.edit(
        { from: text.length, insert: `${head}\n\n}\n` },
        start + 1,
        'input.paginate',
    );
    if (page) await showOnPage(context, start, start);
    return { kind: 'ok' };
}

export const paginateSpecs: readonly CommandSpec[] = [
    {
        id: 'page-menu.add-paginate',
        label: 'Add Text Flow',
        scope: 'application',
        shows: true,
        menuTest: 'page-menu.add-paginate',
        enabled: opened,
        run: addPaginate,
    },
];
