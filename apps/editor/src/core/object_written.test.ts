// A source edit that writes an object in text names it once the session acknowledges it, as a
// command's receipt names one (EDITOR_APP "Objects in text"): by where its call starts in the
// revision acknowledging it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { ChangeSet, Text } from '@codemirror/state';
import { queueSource } from './session_queue';
import { createSessionState } from './session_state';

Object.assign(globalThis, {
    window: globalThis,
    document: {},
    location: { href: 'http://editor.test/' },
});
const pause = (ms = 0) => new Promise<void>((resolve) => setTimeout(resolve, ms));
type Change = { from: number; to: number; insert: string };

/** The source pane showing `shown.text`, as the session uses it. */
const sourcePane = (shown: { text: string }) => ({
    ready: true,
    composing: false,
    doc: () => Text.of(shown.text.split('\n')),
    position() {},
    applyRemote() {},
    select() {},
    showAtoms() {},
    showProblems() {},
    changes(set: ChangeSet) {
        const items: Change[] = [];
        set.iterChanges((from, to, _a, _b, insert) =>
            items.push({ from, to, insert: insert.toString() }),
        );
        return { items, bytes: items.length };
    },
});

/** A session over `held`, which takes each source edit and draws nothing; the objects in text its
 * acknowledgements name are kept in `named`. */
function takingSession(held: { revision: number; text: string }, shown: { text: string }) {
    const named: unknown[] = [];
    const snapshot = (committed: boolean) => ({
        document: 'd',
        revision: String(held.revision),
        ackRevision: String(held.revision),
        highWater: String(held.revision),
        projection: held.text,
        preview: 'current',
        status: 0,
        committed,
        source: '',
        atoms: [],
    });
    const answer = (body: { kind?: string; changes?: Change[] }) => {
        if (body.kind !== 'source') return new Promise(() => {});
        held.text = ChangeSet.of(body.changes!, held.text.length)
            .apply(Text.of(held.text.split('\n')))
            .toString();
        held.revision++;
        return Promise.resolve(snapshot(true));
    };
    const s = createSessionState(
        {
            source: sourcePane(shown),
            publication: {
                frame: { contentWindow: null },
                retire() {},
                upToDate: () => true,
                pendingPages: () => null,
                pendingNear: () => false,
                selecting: () => false,
                base: () => null,
            },
            input: { active: false, onPage: false, interrupt() {}, async refreshFormats() {} },
            events: {
                emit: (name: string, at: unknown) =>
                    void (name === 'object-written' && named.push(at)),
            },
            stageTiming: {},
            checkpoint() {},
            status() {},
            message() {},
            exchange: async (body: never) => ({
                reply: await answer(body),
                rendered: new Promise(() => {}),
            }),
            post: (route: string, body: never) =>
                route === 'command' ? answer(body) : new Promise(() => {}),
        } as never,
        () => {},
    );
    s.state.current = snapshot(false) as never;
    return { s, named };
}

test('a source edit writing an object in text names its call’s start once acknowledged', async () => {
    const held = { revision: 1, text: 'Line \\line(x: 1pt) two' };
    const shown = { text: held.text };
    const { s, named } = takingSession(held, shown);
    // The line's call turned to a group's, which starts where the line's did
    // (commands/text_object_choice.ts lineInText).
    const turned = '\\group(width: 1pt){\\line(x: 1pt)}';
    const set = ChangeSet.of({ from: 5, to: 18, insert: turned }, shown.text.length);
    shown.text = set.apply(Text.of([shown.text])).toString();
    queueSource(s, set, '', 0, undefined, 5);
    await pause(5);
    assert.equal(held.text, shown.text, 'the session took the edit');
    assert.deepEqual(named, [{ start: 5, revision: '2' }]);
    assert.equal(held.text.slice(5, 5 + turned.length), turned);
});
