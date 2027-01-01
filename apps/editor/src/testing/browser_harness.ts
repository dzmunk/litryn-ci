// The in-page harness of component tests (`*.browser-test.ts`), which
// tests/editor_components_browser.mjs bundles and runs in Chrome and Firefox: each test gets a
// fresh fixture element in the real document, with the design tokens and element rules (each
// component brings its own stylesheet) and the tooltips the shell shows, and the run reports every
// result to the runner.
import '../ui/styles/tokens.css';
import '../ui/styles/base.css';
import { showTooltips } from '../ui/kit/tooltip';
type Case = { name: string; run: (root: HTMLElement) => void | Promise<void> };
const cases: Case[] = [];

/** Registers a test; `root` is a fresh element in the page, removed after the test. */
export function test(name: string, run: Case['run']) {
    cases.push({ name, run });
}

/** An element by its tag and hooks (`<input data-test="exceptions.words" key="de">`), so a
 * failure names which one; other values as strings. */
const show = (value: unknown) => {
    if (typeof value === 'string') return JSON.stringify(value);
    if (!(value instanceof Element)) return String(value);
    const hooked = value.closest<HTMLElement>('[data-test]');
    const test = hooked?.dataset.test ? ` data-test="${hooked.dataset.test}"` : '';
    const key = hooked?.dataset.testKey ? ` key="${hooked.dataset.testKey}"` : '';
    return `<${value.localName}${value.id ? ` id="${value.id}"` : ''}${test}${key}>`;
};
export const assert: {
    ok(value: unknown, message: string): asserts value;
    equal<T>(actual: T, expected: T, message: string): void;
} = {
    ok(value: unknown, message: string): asserts value {
        if (!value) throw Error(message);
    },
    equal<T>(actual: T, expected: T, message: string) {
        if (!Object.is(actual, expected))
            throw Error(`${message}: ${show(actual)}, expected ${show(expected)}`);
    },
};

/** Two frames: what the browser tells of a box that changed or came into view has been told. */
export const frames = () =>
    new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));

/** Waits for `done`, which `what` names, a second at most. */
export async function until(done: () => boolean, what: string) {
    for (let i = 0; i < 30 && !done(); ++i) await frames();
    assert.ok(done(), what);
}

type Results = {
    passed: string[];
    failed: { name: string; message: string }[];
    /** The test that runs; null before the first and after the last. */
    running: string | null;
    done: boolean;
};

/** Runs every registered test in order. The results returned are filled as the tests finish. */
export function run(): Results {
    const results: Results = { passed: [], failed: [], running: null, done: false };
    showTooltips(document);
    void runInto(results);
    return results;
}

async function runInto(results: Results) {
    for (const c of cases) {
        results.running = c.name;
        const root = document.createElement('div');
        document.body.append(root);
        try {
            await c.run(root);
            results.passed.push(c.name);
        } catch (error) {
            results.failed.push({
                name: c.name,
                // Firefox's stack leaves out the message: both are reported.
                message: `${String(error)}\n${(error as Error)?.stack ?? ''}`,
            });
        } finally {
            root.remove();
        }
    }
    results.running = null;
    results.done = true;
}
