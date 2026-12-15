/** Application command eligibility; publication readiness is a separate owner. */
export type SessionPhase =
    | 'unconnected'
    | 'disconnected'
    | 'composing'
    | 'querying'
    | 'mutating'
    | 'queued'
    | 'idle';
export function sessionPhase(state: {
    current: unknown;
    disconnected: boolean;
    composing: boolean;
    querying: boolean;
    busy: boolean;
    queued: number;
}): SessionPhase {
    if (!state.current) return 'unconnected';
    if (state.disconnected) return 'disconnected';
    if (state.composing) return 'composing';
    if (state.querying) return 'querying';
    if (state.busy) return 'mutating';
    return state.queued ? 'queued' : 'idle';
}
