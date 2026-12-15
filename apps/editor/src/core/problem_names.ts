// The text of each problem the worker reports by code: the source pane's marks, Problems, and the
// refusals Open, Restore and Dependencies name. One text per code, from the catalogue litryn
// compile reads (protocol/problems.txt, generated into problem_text.ts).
import type { Problem } from '../protocol';
import { problemTexts } from '../problem_text';

export const problemNames: Readonly<Record<number, string>> = problemTexts;
export const problemName = (p: Pick<Problem, 'code'>) =>
    problemTexts[p.code] ?? `Problem ${p.code}`;
