import type { PublicationIdentity } from './publication';

// Explicit test opt-in. Scalars only; no payload, URL, reader or DOM retention.
// Each attempt owns its record, including cancellation while waiting in the queue.
export type InstallationObservation = PublicationIdentity & {
    start: number;
    entered?: number;
    transferred?: number;
    staged?: number;
    commitStarted?: number;
    committed?: number;
    adopted?: number;
    selectionFinished?: number;
    finished?: number;
    drained?: number; // A detached obsolete transfer settled.
    outcome: 'pending' | 'current' | 'cancelled' | 'stale' | 'failed';
};
declare global {
    interface Window {
        litrynInstallationObservations?: InstallationObservation[];
    }
}
export function observeInstallation(identity: PublicationIdentity, start: number) {
    const records = window.litrynInstallationObservations;
    if (!Array.isArray(records) || records.length >= 64) return;
    const record: InstallationObservation = { ...identity, start, outcome: 'pending' };
    records.push(record);
    return record;
}
