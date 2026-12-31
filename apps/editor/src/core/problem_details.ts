// What else there is to say of a problem (protocol.ts ProblemDetails), as the worker answers it
// (app/editor_session_language.c): asked for as problems are shown, however many there are.
import { STAND_INS } from '../../host/protocol_constants.mjs';
import type { Problem, ProblemDetails } from '../protocol';

/** The question `litryn/problems` about `problems`, each known by its code and its place. */
export const asPlaces = (problems: readonly Problem[]) => ({
    problems: problems.map(({ code, at }) => ({ code, at })),
});

/** What the answer says of each problem asked about; of one that is no more, nothing. */
export const detailsIn = (answer: unknown): ProblemDetails[] =>
    (answer as readonly ({ note?: string; command?: number; stands: number } | null)[]).map(
        (told) => {
            if (!told) return {};
            const { note, command, stands } = told;
            return { note, command, stands: STAND_INS[stands] ?? undefined };
        },
    );
