import type { EditorPorts } from './editor_ports';

type Factory = (ports: EditorPorts) => Partial<EditorPorts>;
type Intersection<U> = (U extends unknown ? (value: U) => void : never) extends (
    value: infer I,
) => void
    ? I
    : never;
type Provided<F extends readonly Factory[]> = Intersection<ReturnType<F[number]>>;

// Factory outputs must be compatible individually and complete together. This
// checks declarations, not initialized state; duplicate ownership is checked below.
export function startEditor<const F extends readonly Factory[]>(
    factories: F &
        (Provided<F> extends EditorPorts
            ? unknown
            : { missingPorts: Exclude<keyof EditorPorts, keyof Provided<F>> }),
): Promise<void> {
    // Cyclic bootstrap: factories may capture forward references for later use.
    // This assertion does not promise that later providers are already installed.
    const ports = {} as EditorPorts;
    for (const create of factories) {
        const descriptors = Object.getOwnPropertyDescriptors(create(ports));
        for (const key of Reflect.ownKeys(descriptors)) {
            if (Object.hasOwn(ports, key)) throw new Error(`Duplicate editor port: ${String(key)}`);
        }
        Object.defineProperties(ports, descriptors);
    }
    // Refusal prevents connection, but does not roll back factory side effects.
    return ports.connect();
}
