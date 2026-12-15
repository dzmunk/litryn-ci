// The part of Node's test runner and strict assertions that unit tests (`*.test.ts`) use. The app
// has no Node types (no @types/node), and tests/editor_units.mjs runs these files in Node.
declare module 'node:test' {
    export function test(name: string, run: () => void | Promise<void>): Promise<void>;
}
declare module 'node:assert/strict' {
    interface Assert {
        (value: unknown, message?: string): asserts value;
        equal<T>(actual: unknown, expected: T, message?: string): asserts actual is T;
        notEqual(actual: unknown, expected: unknown, message?: string): void;
        deepEqual<T>(actual: unknown, expected: T, message?: string): asserts actual is T;
        match(value: string, pattern: RegExp, message?: string): void;
        throws(run: () => unknown, expected?: RegExp | object, message?: string): void;
        rejects(
            run: Promise<unknown> | (() => Promise<unknown>),
            expected?: RegExp | object,
        ): Promise<void>;
    }
    const assert: Assert;
    export default assert;
}
