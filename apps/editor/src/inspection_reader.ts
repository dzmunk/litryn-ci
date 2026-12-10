// One reader module per session (OUTPUT, changed-page loads): each publication loads
// a generation into it and binds its queries to that generation, so a retired one answers
// nothing. The module code is compiled once. A module that trapped is discarded; the next
// publication gets a fresh one.
type Factory = (options: {
    instantiateWasm: (
        imports: WebAssembly.Imports,
        ready: (instance: WebAssembly.Instance) => void,
    ) => object;
}) => Promise<any>;
let program: Promise<{ create: Factory; module: WebAssembly.Module }> | null = null;
let shared: Promise<any> | null = null;
/** Fetches and compiles the reader's module once. The app starts this while it composes, so the
 * compile overlaps the session's start and the first publication rather than following the page
 * frame's load (docs/EDITOR_PERFORMANCE.md, Load). */
export function prepareInspectionReader() {
    program ??= Promise.all([
        import(new URL('inspection.mjs', location.href).href),
        fetch(new URL('inspection.wasm', location.href)).then((response) => {
            if (!response.ok) throw Error('Inspection reader unavailable');
            return WebAssembly.compileStreaming(response);
        }),
    ])
        .then(([factory, module]) => ({ create: factory.default as Factory, module }))
        .catch((error) => {
            program = null;
            throw error;
        });
    return program;
}
async function instantiate() {
    const { create, module } = await prepareInspectionReader();
    return create({
        instantiateWasm: (imports, ready) => {
            ready(new WebAssembly.Instance(module, imports));
            return {};
        },
    });
}
export async function createInspectionEngine() {
    shared ??= instantiate().catch((error) => {
        shared = null;
        throw error;
    });
    return shared;
}
export function discardInspectionEngine(engine: unknown) {
    if (shared) void shared.then((current) => current === engine && (shared = null));
}
