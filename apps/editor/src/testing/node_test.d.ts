// The part of Node's test runner and strict assertions that unit tests (`*.test.ts`) use. The app
// has no Node types (no @types/node), and tests/editor_units.mjs runs these files in Node.
declare module 'node:test' {
    export function test(
        name: string,
        run: (context: { mock: typeof mock }) => void | Promise<void>,
    ): Promise<void>;
    /** A clock of the test's own: timers set while it is enabled run as it is ticked. */
    export const mock: {
        method<T extends object, K extends keyof T>(target: T, name: K, implementation: T[K]): void;
        timers: {
            enable(options?: { apis?: string[]; now?: number }): void;
            tick(milliseconds: number): void;
            reset(): void;
        };
    };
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
