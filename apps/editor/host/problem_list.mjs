// A document's problems as its readers keep them, the host its worker's and the page the host's
// (EDITOR_APP "Problems"): a reply tells what changed since the one before it. What is held moves
// with what the reply replaces in the source, as the worker moved its own
// (app/problems_told.h), and the changes are made in that.

/** Whether a problem is a warning, which holds back no output: any other is an error. */
export const warns = ({ code }) => code >= 4000;

/** Where a place ends up when [from, to) is replaced by `inserted` more: how far it moves, null
 * where the replacement cuts it. */
function moves(start, end, { from, to, inserted }) {
    if (end <= from) return 0;
    return start < to ? null : from + inserted - to;
}

/** `problems` behind a replacement in the source's bytes and in the text that shows them. Those it
 * cuts are gone. The very list where none of them goes or moves. */
export function movedProblems(problems, bytes, text) {
    let same = true;
    const next = [];
    for (const problem of problems) {
        const by = moves(problem.at, problem.at + problem.length, bytes),
            shown = moves(problem.from, problem.to, text);
        if (by === 0 && shown === 0) next.push(problem);
        else {
            same = false;
            if (by !== null && shown !== null)
                next.push({
                    ...problem,
                    at: problem.at + by,
                    from: problem.from + shown,
                    to: problem.to + shown,
                });
        }
    }
    return same ? problems : next;
}

/** `problems` with `changes` made in them, each three numbers: behind `kept` more that stay,
 * `removed` go and the next `come` of `added` come. The very list where there are none. */
export function changedProblems(problems, { changes, added }) {
    if (!changes.length && !added.length) return problems;
    const next = [];
    let at = 0,
        taken = 0;
    for (const [kept, removed, come] of changes) {
        if (!(kept + removed <= problems.length - at) || !(come <= added.length - taken))
            throw Error('Contradictory problem changes');
        for (const end = at + kept; at < end; at++) next.push(problems[at]);
        at += removed;
        for (const end = taken + come; taken < end; taken++) next.push(added[taken]);
    }
    if (taken !== added.length) throw Error('Contradictory problem changes');
    for (; at < problems.length; at++) next.push(problems[at]);
    return next;
}

/** Whether `problems` stand in the order they are told in, errors by their place and warnings
 * after them all, each within a source of `bytes` bytes shown by `units` of text. */
export const problemsStand = (problems, bytes, units) =>
    problems.every((problem, i) => {
        const { at, length, from, to } = problem,
            before = i ? problems[i - 1] : null;
        return (
            at + length <= bytes &&
            from <= to &&
            to <= units &&
            (!before || (warns(before) === warns(problem) ? before.at <= at : warns(problem)))
        );
    });
