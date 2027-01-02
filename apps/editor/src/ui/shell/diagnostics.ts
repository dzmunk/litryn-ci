// The Problems panel's developer diagnostics, drawn only while they are open: the document's
// revision and history, the session's queue and stage timing, the render's usage and the build, as
// JSON (`problems.diagnostics`), and one line's measures. The queue counts a change handed to the
// session that waits its turn to be sent as `changing` (core/session_publishing.ts
// `changePublishing`). And what About says of the build.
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

// The measures of a line that are native quantities.
const Q31_32 = ['body', 'target', 'logical', 'optical', 'residual', 'origin', 'left', 'right'];

/** The measures of line `line` of the page shown; '' without one. */
function lineFacts(current: NonNullable<Ports['current']>, line: number) {
    const row = current.usage.lineDetails.find((of) => of.line === line);
    if (current.preview !== 'current' || !row) return '';
    const measures = Object.entries(row).map(([key, value]) =>
        Q31_32.includes(key)
            ? `${key}: ${(Number(value) / 4294967296).toFixed(8)} in (${value} Q31.32)`
            : `${key}: ${value}`,
    );
    return (
        measures.join('\n') +
        '\nflags: 1 soft justified, 2 optical policy, 4 both edges fitted, 8 overfull. Origin is content-local; page margins apply once.'
    );
}

/** The developer diagnostics in `details`: as JSON in `text`, and in `facts` the measures of the
 * line chosen in `line`. `show` brings them up to date. */
export function developerDiagnostics(
    ports: Ports,
    details: HTMLDetailsElement,
    { text, line, facts }: { text: HTMLElement; line: HTMLSelectElement; facts: HTMLElement },
) {
    function show() {
        if (!details.open || !ports.current) return;
        facts.textContent = lineFacts(ports.current, Number(line.value));
        text.textContent = diagnosticsText(ports);
    }
    line.addEventListener('change', show);
    details.addEventListener('toggle', show);
    return { show };
}

/** The build, its protocols, policies and fonts, as About says them. */
export function buildText(ports: Pick<EditorPorts, 'current' | 'host'>) {
    const { build, buildDirty, workerBuild, protocols, fonts } = ports.current!;
    return [
        `${build}${buildDirty ? ' (dirty build)' : ''} · worker ${workerBuild.slice(0, 12)} · app ${protocols.app} · packet ${protocols.inspection} / ABI ${protocols.abi}`,
        `Policies: ${JSON.stringify(ports.host?.policies)}`,
        `Startup font resources: ${fonts.map((font) => `${font.name} ${font.sha256}`).join('; ')}`,
    ].join('\n');
}
