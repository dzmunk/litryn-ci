import type { Problem } from '../src/protocol.ts';

/** A problem as the wire has it, which no page holds yet. */
export type ToldProblem = Omit<Problem, 'key'>;
/** What was replaced of a text: [from, to) by `inserted`. */
export interface Replaced {
    readonly from: number;
    readonly to: number;
    readonly inserted: number;
}
/** What a reply tells of the problems: the changes, each how many stay before it, go and come, and
 * those that come. */
export interface ProblemChanges<P extends ToldProblem = ToldProblem> {
    readonly changes: readonly (readonly [number, number, number])[];
    readonly added: readonly P[];
}
export function warns(problem: { readonly code: number }): boolean;
export function movedProblems<P extends ToldProblem>(
    problems: readonly P[],
    bytes: Replaced,
    text: Replaced,
): readonly P[];
export function changedProblems<P extends ToldProblem>(
    problems: readonly P[],
    told: ProblemChanges<P>,
): readonly P[];
export function problemsStand(
    problems: readonly ToldProblem[],
    bytes: number,
    units: number,
): boolean;
