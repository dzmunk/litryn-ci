// The Export dialog as the page writes it (index.html): who each file is for, why one cannot be made
// said beside its button, the text without room named as it opens, answers that move no button, and
// the question a document with problems is asked about, however many they are.
import { EditorView } from '@codemirror/view';
import page from '../index.html';
import { assert, frames, test, until } from '../testing/browser_harness';
import { ExportDialog } from './export_dialog';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const drawn = (e: Element) => e.getClientRects().length > 0;

const wrongLine = '\\nosuch\n';
/** The problem of each of `wrong` lines, each a call to no command. */
const problemsOf = (wrong: number) =>
    Array.from({ length: wrong }, (_, key) => {
        const from = key * wrongLine.length,
            length = wrongLine.length - 1;
        return { key, code: 2005, at: from, length, from, to: from + length };
    });

/** What there is to say of each problem asked about, once `told`. */
const answersAfter = (told: Promise<void>) => async (asked: readonly { from: number }[]) => {
    await told;
    return asked.map(({ from }) => ({ command: from, stands: 'text' }));
};
/** The dialog as the page writes it, in this document. */
function written() {
    const parsed = new DOMParser().parseFromString(page, 'text/html');
    const dialog = document.importNode(
        parsed.querySelector<HTMLDialogElement>('#export-dialog')!,
        true,
    );
    document.body.append(dialog);
    return dialog;
}

/** The dialog over a document of `pages` pages and the stories `opening` and `notes`, the second
 * without room where `overset`, and of `wrong` lines each a call to no command; its answers are what
 * preflight finds. */
function dialogOver({
    pages = 3,
    overset = false,
    cmyk = '',
    authorized = true,
    wrong = 0,
    told = Promise.resolve(),
} = {}) {
    const dialog = written();
    const shownStories: string[] = [];
    const stories = ['opening', 'notes'].map((id) => ({ id }));
    const graph = {
        outcome: 0,
        pages: Array.from({ length: pages }, (_, i) => ({ id: `p${i}` })),
        stories,
        instances: [],
        identity: { cmykProfile: cmyk },
    };
    const flags = [0, overset ? 1 : 0];
    const ports = {
        commands: { run: async () => ({ kind: 'ok' }) },
        view: new EditorView({ doc: wrongLine.repeat(wrong) }),
        queryProblems: answersAfter(told),
        current: {
            compositionView: 'Publication',
            authorized,
            problems: problemsOf(wrong),
            document: '1',
            revision: '1',
            artifact: { publication: '7' },
        },
        pagesCurrent: async () => {},
        settled: async () => {},
        upToDate: () => true,
        queryProof: async () => ({ preflight: { pages, blocked: overset ? 1 : 0, flags } }),
    };
    const session = {
        sourceKey: () => '1:1',
        publicationKey: () => '7',
        pendingInput: () => false,
        busy: () => Error('busy'),
        idle: () => true,
        state: () => ({ key: '1:1', graph, readPublication: '7', readingGraph: null }),
        read: async () => {},
        capacity: () =>
            stories.map(({ id }, i) => ({
                id,
                readonly: false,
                unplaced: false,
                overset: !!flags[i],
            })),
        story: (id: string) => shownStories.push(id),
        decorations: () => {},
    };
    new ExportDialog(dialog, ports as never, session as never).open();
    const hook = (name: string) => dialog.querySelector<HTMLElement>(`[data-test="${name}"]`)!;
    return { dialog, hook, shownStories, close: () => (dialog.close(), dialog.remove()) };
}
const off = (e: Element) => e.matches(':disabled');

test('Export says who each file is for, and beside a button why its file cannot be made', () => {
    const { dialog, hook, close } = dialogOver();
    const readers = [...dialog.querySelectorAll('h3')].filter(drawn).map((h) => h.textContent);
    assert.equal(
        readers.map((r) => r.trim().replace(/\s+/g, ' ')).join('; '),
        'Before sending a file; To read or print; For a print shop; For an e-reader or a web site; As a picture of one page; For another Litryn user',
        'a section for each',
    );
    assert.ok(off(hook('export.pdf-x4')), 'no press profile, no PDF/X-4');
    const why = hook('export.pdf-x4-why');
    assert.ok(drawn(why) && /CMYK profile/.test(why.textContent!), `why: ${why.textContent}`);
    assert.ok(!off(hook('export.pdf-proof')) && !drawn(hook('export.why')), 'the rest are offered');
    close();
    const press = dialogOver({ cmyk: 'press.icc' });
    assert.ok(!off(press.hook('export.pdf-x4')), 'with its profile it is offered');
    assert.ok(!drawn(press.hook('export.pdf-x4-why')), 'and says nothing');
    press.close();
});

test('A document that cannot be exported still gives its project and its source', () => {
    for (const [document, reason] of [
        [{ pages: 0 }, /no page yet/],
        [{ authorized: false }, /[Tt]rust/],
    ] as const) {
        const { hook, close } = dialogOver(document);
        const why = hook('export.why');
        assert.ok(drawn(why) && reason.test(why.textContent!), `why: ${why.textContent}`);
        for (const name of ['export.pdf-proof', 'export.epub', 'export.svg-page'])
            assert.ok(off(hook(name)), name);
        for (const name of ['export.project', 'export.source'])
            assert.ok(!off(hook(name)), `${name} stays`);
        close();
    }
});

test('Export names the text without room as it opens, and no answer moves a button', async () => {
    const { dialog, hook, shownStories, close } = dialogOver({ overset: true });
    const blockers = hook('export.preflight-blockers');
    assert.ok(/^notes: overset/.test(blockers.textContent!), `named: ${blockers.textContent}`);
    const buttons = [...dialog.querySelectorAll<HTMLElement>('.export__body button')];
    const places = () => buttons.map((b) => (({ x, y }) => `${x},${y}`)(b.getBoundingClientRect()));
    places();
    await document.fonts.ready;
    const before = places().join(' ');
    hook('export.preflight').click();
    for (let i = 0; i < 20; i++) await settle();
    assert.equal(
        hook('export.result').textContent,
        'Pages checked: 3. Only the project and the source can be sent until this text has its room.',
        'answered',
    );
    assert.equal(places().join(' '), before, 'every button stays where it was');
    blockers.querySelector('button')!.click();
    assert.ok(!dialog.open, 'the dialog makes way');
    assert.equal(shownStories.join(), 'notes', 'for the frame of its text');
    close();
});

test('Export asks once its problems are drawn, and its answers stay where they come', async () => {
    let tell = () => {};
    const told = new Promise<void>((resolve) => (tell = resolve)),
        { hook, close } = dialogOver({ wrong: 2, told }),
        answer = hook('export.show-problems'),
        places = () => JSON.stringify(answer.getBoundingClientRect()),
        seen = () => answer.checkVisibility({ visibilityProperty: true });
    hook('export.pdf-proof').click();
    await until(() => !hook('export.problems').hidden, 'the question');
    await frames();
    assert.ok(!seen() && document.activeElement !== answer, 'not asked before its problems are in');
    tell();
    await until(() => document.activeElement === answer, 'the keyboard, as it is asked');
    const before = places();
    assert.ok(seen(), 'asked');
    for (let i = 0; i < 5; i++) await frames();
    assert.equal(places(), before, 'the answers stay');
    close();
});

test('Export asks about however many problems with its answers in view', async () => {
    const { hook, close } = dialogOver({ wrong: 3000 });
    const answers = ['export.show-problems', 'export.anyway'].map(hook),
        answer = hook('export.problems').parentElement!,
        rows = () => [...answer.querySelectorAll('[data-test="problem.item"]')];
    const inView = (what: string) => {
        const { top, bottom } = answer.getBoundingClientRect();
        for (const button of answers) {
            const at = button.getBoundingClientRect();
            assert.ok(at.top >= top && at.bottom <= bottom && at.height > 0, what);
        }
    };
    hook('export.pdf-proof').click();
    await until(() => document.activeElement === answers[0]!, 'the keyboard');
    assert.ok(/3,?000 problems/.test(hook('export.problems').textContent!), 'says how many');
    assert.ok(rows().length < 200, `those near the view alone, ${rows().length}`);
    inView('the answers under the first problems');
    answer.scrollTop = answer.scrollHeight;
    await until(() => /Line 3000/.test(rows().at(-1)?.textContent ?? ''), 'the last problem');
    await frames();
    inView('the answers under the last ones');
    close();
});
