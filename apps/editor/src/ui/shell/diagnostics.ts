// The Problems panel's diagnostics (`problems.diagnostics`): the document's revision and history,
// the session's queue and stage timing, the render's usage and the build, as JSON. The queue counts
// a change handed to the session that waits its turn to be sent as `changing`
// (core/session_publishing.ts `changePublishing`).
import type { EditorPorts } from '../../editor_ports';

type Ports = Pick<
    EditorPorts,
    | 'current'
    | 'host'
    | 'stageTiming'
    | 'pending'
    | 'pendingBytes'
    | 'changing'
    | 'continuation'
    | 'busy'
    | 'querying'
    | 'wantedRender'
    | 'renderSchedule'
    | 'installation'
    | 'draining'
    | 'preparedFrame'
    | 'installationUrl'
    | 'installedUrl'
    | 'store'
>;

// The render's stages, in the order its usage counts their CPU time.
const CPU_STAGES = [
    'semantic preview',
    'shaping',
    'linebreak',
    'hyphen discovery',
    'selection/replay',
    'geometry',
    'display capture',
    'outlines',
    'inspection',
    'serialization',
];

/** The diagnostics of the document the session holds. */
export function diagnosticsText(ports: Ports) {
    const current = ports.current!;
    return JSON.stringify(
        {
            document: current.document,
            revision: current.revision,
            history: current.cursor + '/' + current.steps,
            timing: ports.stageTiming,
            queue: {
                pendingCommands: ports.pending.length,
                pendingBytes: ports.pendingBytes,
                visualPending: ports.continuation.pending,
                changing: ports.changing,
                busy: ports.busy,
                querying: ports.querying,
                wantedRender: ports.wantedRender,
                scheduled: ports.renderSchedule.pending,
                installing: !!ports.installation,
                draining: ports.draining,
                preparing: !!ports.preparedFrame,
                installationUrl: ports.installationUrl,
                installedUrl: ports.installedUrl,
            },
            flow: current.flow,
            allocationBytes: {
                retained: current.liveBytes,
                sessionPeak: current.peakBytes,
            },
            composition: ports.store.get().model.composition?.state ?? null,
            usage:
                current.preview === 'current'
                    ? current.usage
                    : {
                          available: false,
                          // A diagnostic, never shown as a message.
                          why: 'no current render: effect and provider counters unavailable',
                          cpuUs: current.usage.cpuUs,
                      },
            cpuStageNames: CPU_STAGES,
            cpuUnits: 'host process CPU microseconds; zero may be below clock resolution',
            protocols: current.protocols,
            build: current.build,
            worker: current.workerBuild,
            policies: ports.host?.policies,
            fonts: current.fonts,
        },
        null,
        2,
    );
}
