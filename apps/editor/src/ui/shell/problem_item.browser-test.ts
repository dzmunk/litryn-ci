import { assert, test } from '../../testing/browser_harness';
import type { Problem, StandIn } from '../../protocol';
import { type ProblemActions, problemItem } from './problem_item';

const text = '\\style(body, leading: twelve)\n\\paginate(report){Some \\hilight{words}.}\n';

/** What acts on the problems of `text`, each call recorded; the source changes with `change`. */
function recorded() {
    const calls: string[] = [];
    let current = true;
    const acts: ProblemActions = {
        text,
        declared: [],
        said: (problem) => `Text ${problem.code}`,
        line: (at) => text.slice(0, at).split('\n').length,
        current: () => current,
        show: (problem) => calls.push(`show ${problem.from}`),
        fix: (fix) => calls.push(`fix ${fix.kind}`),
        ontoPage: (from) => calls.push(`move ${from}`),
    };
    return { calls, acts, change: () => (current = false) };
}
const problemAt = (written: string, code: number, more: Partial<Problem> = {}): Problem => {
    const from = text.indexOf(written);
    return { code, from, to: from + written.length, ...more };
};
const labels = (item: HTMLElement) =>
    [...item.querySelectorAll('button')].map((b) => b.textContent).join(' | ');

test('a problem names its object, its source and line, what is wrong and what stands in its place', (root) => {
    const { acts } = recorded();
    const item = problemItem(
        problemAt('leading: twelve', 3035, {
            command: 0,
            note: 'leading takes a number',
            stands: 'option',
        }),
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
    const words = classes.map((stands) => {
        const item = problemItem(problemAt('twelve', 3035, { command: 0, stands }), acts);
        root.append(item);
        return item.querySelector('p:last-of-type')!.textContent;
    });
    assert.equal(new Set(words).size, classes.length, 'a text for each class');
    const warning = problemItem(problemAt('leading: twelve', 4005, { command: 0 }), acts);
    root.append(warning);
    assert.equal(warning.querySelectorAll('p').length, 2, 'nothing stands for a warning');
    assert.ok(warning.textContent!.startsWith('Warning Style body'), 'says it is a warning');
    assert.equal(warning.dataset.severity, 'warning', 'a warning');
});

test('its controls show it, put it right and move it, while its source stands', (root) => {
    const { acts, calls, change } = recorded();
    const from = text.indexOf('\\hilight');
    const unknown = problemItem(
        problemAt('\\hilight{words}', 2005, { command: from, stands: 'text' }),
        acts,
    );
    const off = problemItem(problemAt('\\paginate', 4005), acts);
    root.append(unknown, off);
    assert.equal(
        labels(unknown),
        'Show in Source | Remove the command and keep its text',
        'its controls',
    );
    assert.equal(labels(off), 'Show in Source | Bring onto Page', 'its controls');
    for (const b of [...unknown.querySelectorAll('button'), ...off.querySelectorAll('button')])
        b.click();
    const place = text.indexOf('\\paginate');
    assert.equal(
        calls.join(', '),
        `show ${from}, fix remove-command, show ${place}, move ${place}`,
        'each acts on its problem',
    );
    change();
    unknown.querySelector('button')!.click();
    assert.equal(calls.length, 4, 'nothing acts on a source that has changed');
});

test('without a way to fix, as in Export, a problem is only shown', (root) => {
    const { acts } = recorded();
    const { fix, ontoPage, ...shown } = acts;
    assert.ok(!!fix && !!ontoPage, 'both given before');
    const item = problemItem(problemAt('\\hilight{words}', 2005), shown);
    root.append(item);
    assert.equal(labels(item), 'Show in Source', 'its controls');
});
