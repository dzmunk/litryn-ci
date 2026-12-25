import { assert, test } from '../../testing/browser_harness';
import { showCapacity } from './story_capacity';

const report = (id: string, overset: boolean | null) => ({
    id,
    readonly: false,
    unplaced: false,
    overset,
});

/** Problems' list and Advanced publication's story list in `root`, shown for `notes` overset and
 * `body` composing; what their buttons chose. */
function lists(root: HTMLElement) {
    const problems = document.createElement('ul');
    problems.id = 'capacity-problems';
    const stories = document.createElement('ul');
    stories.id = 'publishing-story-status';
    root.append(problems, stories);
    const shown: string[] = [];
    const at = { stories, pick: () => {}, show: (story: string) => void shown.push(story) };
    const show = (notes: boolean | null, body: boolean | null) =>
        showCapacity(at, [report('notes', notes), report('body', body)], true, () => {});
    show(true, null);
    const select = () =>
        problems.querySelector<HTMLButtonElement>(
            '[data-test-key="notes"] [data-test="problems.capacity-show"]',
        )!;
    const rows = () => [...problems.children, ...stories.children];
    return { problems, stories, shown, show, select, rows };
}

test('a story’s rows stand while another story’s report changes, so a press on them lands', (root) => {
    const { stories, shown, show, select } = lists(root);
    const before = [select(), stories.children[0]];
    // `body` is composed meanwhile: it fits, and `notes` still does not.
    show(true, false);
    assert.equal(select(), before[0], 'Select Frame is the button pressed');
    assert.equal(stories.children[0], before[1], 'its story row too');
    assert.equal(stories.children.length, 2, 'both stories listed');
    select().click();
    assert.equal(shown.join(), 'notes', 'the press chose its story');
});

test('a story composed again keeps its rows where they stood, being read and claiming nothing', (root) => {
    const { problems, stories, shown, show, select, rows } = lists(root);
    const was = rows(),
        button = select();
    const place = () => {
        const { left, top } = select().getBoundingClientRect();
        return `${left},${top}`;
    };
    const pressedAt = place();
    show(null, null);
    assert.equal(place(), pressedAt, 'Select Frame stands where it was, whatever its row says');
    const now = rows();
    assert.equal(
        now.length === was.length && now.every((row, i) => row === was[i]),
        true,
        'every row stands',
    );
    assert.equal(
        now.every((row) => row.getAttribute('aria-busy') === 'true'),
        true,
        'each is being read',
    );
    assert.equal(
        now.some((row) => /fits|overset/.test(row.textContent ?? '')),
        false,
        'none claims fits or overset',
    );
    assert.equal(select(), button, 'Select Frame is still the button pressed');
    assert.equal(select().disabled, false, 'and can be pressed');
    select().click();
    assert.equal(shown.join(), 'notes', 'the press chose its story');
    // The page answers: each row says what it read, the same element; one no longer a problem goes.
    show(false, true);
    assert.equal(problems.querySelector('[data-test-key="notes"]'), null, 'notes fits');
    assert.equal(stories.children[0], was[1], 'its story row is the one it was');
    assert.ok(/notes: fits/.test(stories.children[0]!.textContent ?? ''), 'and says so');
    assert.equal(stories.children[0]!.hasAttribute('aria-busy'), false, 'read');
    assert.equal(problems.querySelectorAll('li').length, 1, 'body is listed');
});
