// One reader module per session (NATIVE_INSPECTION, incremental reader): each publication loads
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
async function instantiate() {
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
    const { create, module } = await program;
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
