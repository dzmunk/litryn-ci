// From the page to its source and back, and in Source from a name to where it is declared.
import { say } from '../messages/say';
import { loadPart } from '../state/code_parts';
import { documentCommand as command } from './document_commands';
import type { CommandSpec } from './registry';
import { reveal } from './reveal_command';

const declaration = () => loadPart(() => import('./declaration_command'));

export const revealSpecs: readonly CommandSpec[] = [
    // The selection's declaration in the source pane; the pane toggle (Ctrl+`) opens it too.
    command('selection.show-in-source', 'Show in Source', (context) => reveal(context, true), {
        shows: false,
    }),
    // The source selection on the page: the source pane's header, and F6's way back.
    command('selection.show-on-page', 'Show on Page', (context) => reveal(context, false), {
        shows: true,
    }),
    {
        // Of the name at Source's caret; `pressed` when a press on it asks.
        id: 'source.show-declaration',
        label: 'Show Declaration',
        scope: 'text',
        shows: false,
        keys: ['F12'],
        menuTest: 'source.show-declaration',
        enabled: ({ selection: { subject } }) =>
            (subject.kind === 'text' && !subject.page) || say('reveal.name-first'),
        run: async (context, pressed) =>
            (await declaration()).showDeclaration(context, pressed === true),
    },
];
