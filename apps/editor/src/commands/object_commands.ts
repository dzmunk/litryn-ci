// The Object and Page menus (docs/EDITOR_APP.md): each verb is a command whose state the menu
// shows; a Layers verb acts on the selected objects by the one rule (object_actions.ts), which
// Layers' own buttons run too, and Pages on the page the selection is about; each says why when
// nothing changed.
import { canDeletePage, flowName, producerOf } from '../edits/pages';
import { type ObjectPick, pickRead } from './object_pick';
import { say } from '../messages/say';
import type { ObjectAction, PageAction } from '../state/events';
import type { EditorState, Outcome } from '../state/slices';
import {
    bringOntoPage,
    type KeyedChange,
    pressObjects,
    type PressedRows,
    writeKeyed,
} from './object_actions';
import { refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';
import { textWrapSpecs } from './text_wrap';

const objectSelected = (state: EditorState): Availability =>
    state.selection.subject.kind === 'object' ? true : say('commands.select-object');
const pageChosen = (state: EditorState): Availability =>
    state.selection.page ? true : say('commands.needs-pages');

/** The Page menu names the page in resolved order. Move and Settings act on the
 * entire text flow, including pages written in its text. Delete takes one written page. */
function chosenPage(state: EditorState) {
    const graph = state.model.publishing?.graph;
    const index = graph?.pages.findIndex((p) => p.id === state.selection.page) ?? -1;
    return graph && index >= 0 ? { graph, index, page: graph.pages[index]! } : null;
}
const byOwner = (label: string, flow?: string) => (state: EditorState) => {
    const chosen = chosenPage(state);
    if (!chosen) return label;
    const owner = producerOf(chosen.graph, chosen.index);
    return flow && owner !== chosen.page.id
        ? `${flow} · ${flowName(owner)}`
        : `${label} · ${chosen.index + 1}`;
};
const removePage = (state: EditorState): Availability => {
    const chosen = chosenPage(state);
    return chosen && !canDeletePage(chosen.page)
        ? say('publishing.page-delete-made')
        : pageChosen(state);
};

/** Hands the verb to its owner and reports what it said. */
function hand(
    context: CommandContext,
    owner: 'object-action' | 'page-action',
    action: string,
): Promise<Outcome> {
    return new Promise((resolve) => {
        const done = (reason: string) => {
            resolve(reason ? refused(reason) : { kind: 'ok' });
        };
        const heard =
            owner === 'object-action'
                ? context.events.emit(owner, { action: 'isolate', done })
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
    run: (context, arg) =>
        action === 'isolate'
            ? hand(context, 'object-action', action)
            : pressObjects(context, action, arg as PressedRows | undefined),
});
/** A verb Pages acts on; its id is its menu item's hook. */
const pageVerb = (
    spec: Pick<CommandSpec, 'id' | 'label' | 'title' | 'menuTest' | 'shows'>,
    action: PageAction,
): CommandSpec => ({
    ...spec,
    scope: 'application',
    enabled: action === 'delete' ? removePage : pageChosen,
    run: (context) => hand(context, 'page-action', action),
});
export const objectSpecs: readonly CommandSpec[] = [
    // What Layers writes by the keys it shows (its forms, a drag, Convert to Path, a use's inputs),
    // and Add and Delete Page, an object drawn or placed and a picture replaced, by the keys they
    // name.
    {
        id: 'object.change',
        label: 'Change Objects',
        scope: 'application',
        shows: false,
        run: (context, arg) => writeKeyed(context, arg as KeyedChange),
    },
    // Problems' Bring onto Page for an object it names standing wholly off its page; the notice
    // says why not.
    {
        id: 'object.onto-page',
        label: 'Bring onto Page',
        scope: 'application',
        shows: false,
        run: (context, arg) => bringOntoPage(context, arg as number),
    },
    // A choice on the page, Review's Select Frame or a story's controls, once what it names is
    // read.
    {
        id: 'object.pick',
        label: 'Select Object',
        scope: 'application',
        shows: false,
        run: (context, arg) => pickRead(context, arg as ObjectPick),
    },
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
        run: (context) => pressObjects(context, 'duplicate'),
    },
    ...textWrapSpecs,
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
            title: byOwner('Delete Page'),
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
