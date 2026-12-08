// The in-page harness of component tests (`*.browser-test.ts`), which
// tests/editor_components_browser.mjs bundles and runs in Chrome and Firefox: each test gets a
// fresh fixture element in the real document, with the design tokens and element rules (each
// component brings its own stylesheet), and the run reports every result to the runner.
import '../ui/styles/tokens.css';
import '../ui/styles/base.css';
type Case = { name: string; run: (root: HTMLElement) => void | Promise<void> };
const cases: Case[] = [];

/** Registers a test; `root` is a fresh element in the page, removed after the test. */
export function test(name: string, run: Case['run']) {
    cases.push({ name, run });
}

const show = (value: unknown) =>
    typeof value === 'string' ? JSON.stringify(value) : String(value);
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

type Results = { passed: string[]; failed: { name: string; message: string }[] };

/** Runs every registered test in order and reports the results. */
export async function run(): Promise<Results> {
    const results: Results = { passed: [], failed: [] };
    for (const c of cases) {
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
    return results;
}
