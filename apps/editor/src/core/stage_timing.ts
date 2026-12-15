// The timings of the session's stages the editor shows and the journeys read: the last command's
// round trip, the last render, the source queue's wait and the last publication's installation.
import type { NativePreview } from '../native_bridge';
import type { PublicationTransfer } from '../publication';

/** The plan reuse a publication's reader reports, or null when it reports none. */
type ReuseStatistics = {
    version: number;
    hits: number;
    misses: number;
    keyBytes: number;
    comparisonBytes: number;
    probes: number;
    restacked: number;
} | null;

export interface StageTiming {
    publication?: {
        document: string;
        revision: string;
        publication: string;
        generation?: string;
        phase: string;
        error?: string;
    };
    command?: {
        document: string;
        revision: string;
        kind: unknown;
        cpuUs: number;
        roundTripMs: number;
    };
    render?: { document: string; revision: string; roundTripMs: number };
    sourceQueueWaitMs?: number;
    frame?: {
        document: string;
        revision: string;
        publication: string;
        readinessMs: number;
        transfer?: PublicationTransfer;
        planReuse?: ReuseStatistics;
        paint?: {
            pages: number;
            reusedPages: number;
            parsedPages: number;
            reusedOutlines: number;
        };
        readerMarks: { name: string; ms: number }[];
    };
}

// Bounded diagnostics only. Timings never decide queue order or frame authority.
export function reuseStatistics(p: NativePreview | undefined): ReuseStatistics {
    const values = p?.planReuse();
    if (!values || values.length !== 7 || values[0] !== 3) return null;
    return {
        version: 3,
        hits: values[1],
        misses: values[2],
        keyBytes: values[3],
        comparisonBytes: values[4],
        probes: values[5],
        restacked: values[6],
    };
}
