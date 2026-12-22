// The Object and Page menus (docs/EDITOR_APP.md): each verb is a command whose state the menu
// shows; Layers acts on the selected objects and Pages on the page the selection is about, as
// their own buttons do, and say why when nothing changed.
import { say } from '../messages/say';
import type { ObjectAction, PageAction } from '../state/events';
import type { EditorState, Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';

const objectSelected = (state: EditorState): Availability =>
    state.selection.subject.kind === 'object' ? true : say('commands.select-object');
const pageChosen = (state: EditorState): Availability =>
    state.selection.page ? true : say('commands.needs-pages');

/** Whether the chosen page is a text flow's (made by its text, or written in it): its verbs then
 * act on the whole flow, and say so (EDITOR_APP "Pages: text flows and pages"). */
function flowChosen(state: EditorState) {
    const graph = state.model.publishing?.graph;
    const page = graph?.pages.find((p) => p.id === state.selection.page);
    return !!page && (page.flow ?? page.written) !== null;
}
const byOwner = (page: string, flow: string) => (state: EditorState) =>
    flowChosen(state) ? flow : page;

/** Hands the verb to its owner and reports what it said. */
function hand(
    context: CommandContext,
    owner: 'object-action' | 'page-action',
    action: string,
): Promise<Outcome> {
    return new Promise((resolve) => {
        const done = (reason: string) => {
            if (reason) context.notify(reason);
            resolve(reason ? refused(reason) : { kind: 'ok' });
        };
        const heard =
            owner === 'object-action'
                ? context.events.emit(owner, { action: action as ObjectAction | 'duplicate', done })
                : context.events.emit(owner, { action: action as PageAction, done });
        if (!heard) done(say('editor.no-document'));
    });
}

/** A verb Layers acts on; its id is its menu item's hook. */
const objectVerb = (
    spec: Pick<CommandSpec, 'id' | 'label' | 'menuTest' | 'shows' | 'keys'>,
    action: ObjectAction,
    enabled = objectSelected,
): CommandSpec => ({
    ...spec,
    scope: 'object',
    enabled,
    run: (context) => hand(context, 'object-action', action),
});
/** A verb Pages acts on; its id is its menu item's hook. */
const pageVerb = (
    spec: Pick<CommandSpec, 'id' | 'label' | 'title' | 'menuTest' | 'shows'>,
    action: PageAction,
): CommandSpec => ({
    ...spec,
    scope: 'application',
    enabled: pageChosen,
    run: (context) => hand(context, 'page-action', action),
});
export const objectSpecs: readonly CommandSpec[] = [
    {
        id: 'object.duplicate',
        label: 'Duplicate',
        menuTest: 'object-menu.duplicate',
        keys: ['Ctrl+D'],
        scope: 'object',
        shows: false,
        hidden: ({ selection: { subject } }) =>
            subject.kind !== 'object' || !subject.key || !!subject.group || !!subject.artworkUse,
        enabled: objectSelected,
        run: (context) => hand(context, 'object-action', 'duplicate'),
    },
    objectVerb(
        {
            id: 'object-menu.front',
            label: 'Bring to Front',
            menuTest: 'object-menu.front',
            keys: ['Ctrl+Shift+]'],
            shows: false,
        },
        'front',
    ),
    objectVerb(
        {
            id: 'object-menu.forward',
            label: 'Bring Forward',
            menuTest: 'object-menu.forward',
            keys: ['Ctrl+]'],
            shows: false,
        },
        'forward',
    ),
    objectVerb(
        {
            id: 'object-menu.backward',
            label: 'Send Backward',
            menuTest: 'object-menu.backward',
            keys: ['Ctrl+['],
            shows: false,
        },
        'backward',
    ),
    objectVerb(
        {
            id: 'object-menu.back',
            label: 'Send to Back',
            menuTest: 'object-menu.back',
            keys: ['Ctrl+Shift+['],
            shows: false,
        },
        'back',
    ),
    objectVerb(
        {
            id: 'object-menu.group',
            label: 'Group',
            menuTest: 'object-menu.group',
            keys: ['Ctrl+G'],
            shows: false,
        },
        'group',
    ),
    objectVerb(
        {
            id: 'object-menu.ungroup',
            label: 'Ungroup',
            menuTest: 'object-menu.ungroup',
            keys: ['Ctrl+Shift+G'],
            shows: false,
        },
        'ungroup',
    ),
    // Isolate also ends an isolation, with nothing selected.
    objectVerb(
        {
            id: 'object-menu.isolate',
            label: 'Isolate',
            menuTest: 'object-menu.isolate',
            shows: false,
        },
        'isolate',
        pageChosen,
    ),
];

export const pageMenuSpecs: readonly CommandSpec[] = [
    pageVerb(
        { id: 'page-menu.add', label: 'Add Page', menuTest: 'page-menu.add', shows: true },
        'add',
    ),
    pageVerb(
        {
            id: 'page-menu.delete',
            label: 'Delete Page',
            menuTest: 'page-menu.delete',
            shows: false,
        },
        'delete',
    ),
    pageVerb(
        {
            id: 'page-menu.earlier',
            label: 'Move Page Earlier',
            title: byOwner('Move Page Earlier', 'Move Text Flow Earlier'),
            menuTest: 'page-menu.earlier',
            shows: false,
        },
        'earlier',
    ),
    pageVerb(
        {
            id: 'page-menu.later',
            label: 'Move Page Later',
            title: byOwner('Move Page Later', 'Move Text Flow Later'),
            menuTest: 'page-menu.later',
            shows: false,
        },
        'later',
    ),
    pageVerb(
        {
            id: 'page-menu.decorations',
            label: 'Decorations…',
            menuTest: 'page-menu.decorations',
            shows: false,
        },
        'decorations',
    ),
    {
        id: 'page-menu.settings',
        label: 'Page Settings',
        title: byOwner('Page Settings', 'Text Flow Settings'),
        scope: 'application',
        shows: false,
        menuTest: 'page-menu.settings',
        enabled: pageChosen,
        run: ({ events }) => void events.emit('show-document'),
    },
];
