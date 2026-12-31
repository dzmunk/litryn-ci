import { assert, frames, test, until } from '../../testing/browser_harness';
import type { ProblemFix } from '../../core/problem_fixes';
import type { StandIn } from '../../protocol';
import { type ProblemActions, problemItem, refreshItem } from './problem_item';

const text = '\\style(body, leading: twelve)\n\\paginate(report){Some \\hilight{words}.}\n';

const unwrap: ProblemFix = {
    kind: 'remove-command',
    label: 'Remove the command and keep its text',
    changes: [],
    caret: 0,
};

/** What acts on the problems of `text`, each call recorded: a call to no command (2005) has one
 * fix, any other problem none. The source changes with `change`. */
function recorded() {
    const calls: string[] = [];
    let current = true;
    const acts: ProblemActions = {
        text: () => text,
        said: (problem) => `Text ${problem.code}`,
        line: (at) => text.slice(0, at).split('\n').length,
        current: () => current,
        show: (problem) => calls.push(`show ${problem.from}`),
        async fixes(problems) {
            calls.push(`ask ${problems.map(({ from }) => from).join(' ')}`);
            return problems.map(({ code }) => (code === 2005 ? [unwrap] : []));
        },
        fix: (fix) => calls.push(`fix ${fix.kind}`),
        ontoPage: (from) => calls.push(`move ${from}`),
    };
    return { calls, acts, change: () => (current = false) };
}
const problemAt = (written: string, code: number) => {
    const from = text.indexOf(written);
    return { code, from, to: from + written.length };
};
const labels = (item: HTMLElement) =>
    [...item.querySelectorAll('button')].map((b) => b.textContent).join(' | ');
const MENDED = 'Show in Source | Remove the command and keep its text';

test('a problem names its object, its source and line, what is wrong and what stands in its place', (root) => {
    const { acts } = recorded();
    const item = problemItem(
        problemAt('leading: twelve', 3035),
        { command: 0, note: 'leading takes a number', stands: 'option' },
        acts,
    );
    root.append(item);
    const [about, said, stands] = [...item.querySelectorAll('p')].map((p) => p.textContent);
    assert.equal(about, 'Style body leading: twelve Line 1', 'its object, source and line');
    assert.equal(said, 'Text 3035; leading takes a number.', 'what is wrong');
    assert.equal(
        stands,
        'It is left out, with what cannot stand without it.',
        'what stands in its place',
    );
    assert.equal(item.dataset.severity, 'error', 'an error');
});

test('each class of stand-in has its own words, and a warning none', (root) => {
    const { acts } = recorded();
    const classes: StandIn[] = [
        'closed',
        'text',
        'option',
        'declaration',
        'object',
        'file',
        'layout',
        'reference',
        'export',
        'document',
    ];
    const wordsOf = (code: number, stands: StandIn) => {
        const item = problemItem(problemAt('twelve', code), { command: 0, stands }, acts);
        root.append(item);
        return item.querySelector('p:last-of-type')!.textContent;
    };
    const words = classes.map((stands) => wordsOf(3035, stands));
    assert.equal(new Set(words).size, classes.length, 'a text for each class');
    assert.ok(!words.includes(wordsOf(3421, 'file')), 'a missing font leaves nothing out');
    const warning = problemItem(problemAt('leading: twelve', 4005), { command: 0 }, acts);
    root.append(warning);
    assert.equal(warning.querySelectorAll('p').length, 2, 'nothing stands for a warning');
    assert.ok(warning.textContent!.startsWith('Warning Style body'), 'says it is a warning');
    assert.equal(warning.dataset.severity, 'warning', 'a warning');
});

test('its controls show it, put it right and move it, while its source stands', async (root) => {
    const { acts, calls, change } = recorded();
    const from = text.indexOf('\\hilight');
    const unknown = problemItem(
        problemAt('\\hilight{words}', 2005),
        { command: from, stands: 'text' },
        acts,
    );
    const off = problemItem(problemAt('\\paginate', 4005), {}, acts);
    root.append(unknown, off);
    const place = text.indexOf('\\paginate');
    assert.equal(labels(unknown), 'Show in Source', 'its control at once');
    await until(() => labels(unknown) === MENDED, 'its controls once it is seen');
    assert.equal(calls.splice(0).join(), `ask ${from} ${place}`, 'one question about both');
    assert.equal(labels(off), 'Show in Source | Bring onto Page', 'its controls');
    for (const b of [...unknown.querySelectorAll('button'), ...off.querySelectorAll('button')])
        b.click();
    assert.equal(
        calls.join(', '),
        `show ${from}, fix remove-command, show ${place}, move ${place}`,
        'each acts on its problem',
    );
    change();
    unknown.querySelector('button')!.click();
    assert.equal(calls.length, 4, 'nothing acts on a source that has changed');
});

test('without a way to fix, as in Export, a problem is only shown', async (root) => {
    const { acts } = recorded();
    const { fixes, fix, ontoPage, ...shown } = acts;
    assert.ok(!!fixes && !!fix && !!ontoPage, 'each given before');
    const item = problemItem(problemAt('\\hilight{words}', 2005), {}, shown);
    root.append(item);
    await frames();
    assert.equal(labels(item), 'Show in Source', 'its controls');
});

test('a problem out of view asks nothing until it comes into view, and stands without an answer', async (root) => {
    const { acts, calls } = recorded();
    const problem = problemAt('\\hilight{words}', 2005);
    const item = problemItem(problem, {}, acts),
        lone = problemItem(problem, {}, { ...acts, fixes: () => Promise.reject(Error('gone')) });
    root.hidden = true;
    root.append(item, lone);
    await frames();
    assert.equal(calls.length, 0, 'questions while hidden');
    root.hidden = false;
    await until(() => labels(item) === MENDED, 'its fix once shown');
    assert.equal(labels(lone), 'Show in Source', 'the one without an answer');
    root.hidden = true;
    await frames();
    root.hidden = false;
    await frames();
    assert.equal(calls.join(), `ask ${problem.from}`, 'the only question, when shown again too');
});

test('an item that shows its problem anew keeps its controls, and the keyboard', async (root) => {
    const { acts, calls } = recorded();
    const problem = problemAt('\\hilight{words}', 2005),
        details = { command: problem.from, stands: 'text' } as const;
    const item = problemItem(problem, details, acts);
    root.append(item);
    await until(() => labels(item) === MENDED, 'its fix');
    const [show, fix] = item.querySelectorAll('button');
    fix!.focus();
    // The same problem in another text: its line and its place are others, and it is asked anew.
    const later = {
            ...acts,
            text: () => `\n\n${text}`,
            line: (at: number) => acts.line(at - 2) + 2,
        },
        moved = { ...problem, from: problem.from + 2, to: problem.to + 2 };
    refreshItem(item, moved, { ...details, command: moved.from }, later);
    assert.equal(item.querySelector('.problem-item__line')!.textContent, 'Line 4', 'its line now');
    await until(() => calls.length === 2, 'its fixes asked again');
    await frames();
    assert.equal(document.activeElement, fix, 'the keyboard on the same control');
    show!.click();
    assert.equal(calls.at(-1), `show ${moved.from}`, 'its controls act on it as it is now');
    // One that is no more a mistake with a fix loses it, and no other control.
    refreshItem(item, moved, {}, { ...later, fixes: async () => [[]] });
    await until(() => labels(item) === 'Show in Source', 'its fix gone');
    assert.equal(item.querySelector('button'), show, 'the other stays');
});
