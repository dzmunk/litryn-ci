// What Link…, Edit Link, Remove Link and Open Link ask and give the session, over Source's range,
// where the reading of the text says what link stands round it.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { say } from '../messages/say';
import { SELECTED, selectedInSource } from '../testing/selected_edit_fixture';
import { editLink, insertLink, openLink, removeLink } from './link_commands';

/** Source's range in a link to `link`, or in none (null). */
function setup(link: string | null) {
    const opened: string[] = [];
    Object.assign(globalThis, { window: { open: (to: string) => void opened.push(to) } });
    return { ...selectedInSource({ reading: { link, refused: '' } }), opened };
}

const change = (link: string | null) => ({ kind: 'link-edit', ...SELECTED, link });

test('Link… asks a new link’s target and gives it to the words, a web or mail address its scheme', async () => {
    for (const [typed, link] of [
        ['https://a.example/x', 'https://a.example/x'],
        ['intro', 'intro'],
        ['www.example.org/a', 'https://www.example.org/a'],
        ['name@example.org', 'mailto:name@example.org'],
        ['mailto:name@example.org', 'mailto:name@example.org'],
        ['example.org', 'example.org'],
    ] as const) {
        const { context, asked, sent, said } = setup(null);
        await insertLink(context);
        const { title, value, action, choose } = asked[0]!;
        assert.deepEqual([title, value, action], ['Link', 'https://', 'Link']);
        assert.deepEqual(sent, [], 'nothing before its answer');
        assert.equal(await choose(typed), null);
        assert.deepEqual([sent, said], [[change(link)], []], typed);
    }
});

test('a scheme alone is no address, which the dialog says and asks again', async () => {
    const { context, asked, sent, said } = setup(null);
    await insertLink(context);
    assert.equal(await asked[0]!.choose('https://'), say('edits.link-target'));
    assert.deepEqual([sent, said], [[], []]);
});

test('in a link both commands show its target and change that; outside one Edit Link has none', async () => {
    for (const command of [insertLink, editLink]) {
        const { context, asked, sent } = setup('intro');
        await command(context);
        const { title, value, action, choose } = asked[0]!;
        assert.deepEqual([title, value, action], ['Edit Link', 'intro', 'Change']);
        await choose('end');
        assert.deepEqual(sent, [change('end')]);
    }
    const { context, asked, said } = setup(null);
    await editLink(context);
    assert.deepEqual([asked, said], [[], [say('edits.link-none')]]);
});

test('Remove Link takes the links of the text away; Open Link opens an address, never an id', async () => {
    const removing = setup('intro');
    await removeLink(removing.context);
    assert.deepEqual(removing.sent, [change(null)]);
    for (const [link, opened, said] of [
        ['https://a.example', ['https://a.example'], []],
        ['intro', [], [say('text.link-not-address', { target: 'intro' })]],
        ['', [], [say('text.link-not-address', { target: '' })]],
        [null, [], [say('edits.link-none')]],
    ] as const) {
        const opening = setup(link);
        await openLink(opening.context);
        assert.deepEqual([opening.opened, opening.said], [opened, said], String(link));
    }
});
