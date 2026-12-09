// A reader module as the tests drive it: each successful load makes the generation every later
// query names, and retire retires that generation (NATIVE_INSPECTION, incremental reader). The
// module's own exports, memory and allocator pass through, so a test still sees exactly what the
// module answers for a generation, including refusals once it is retired.
export function readerModule(module) {
    let generation = 0;
    return new Proxy(module, {
        get(target, name) {
            const value = target[name];
            if (
                typeof name !== 'string' ||
                !name.startsWith('_litryn_') ||
                typeof value !== 'function'
            )
                return value;
            if (
                name === '_litryn_inspection_abi_version' ||
                name === '_litryn_inspection_generation' ||
                name === '_litryn_inspection_load_changed' ||
                name === '_litryn_inspection_same'
            )
                return value.bind(target);
            if (name === '_litryn_inspection_load')
                return (...args) => {
                    const status = value.call(target, ...args);
                    if (status === 0) generation = target._litryn_inspection_generation();
                    return status;
                };
            return (...args) => value.call(target, generation, ...args);
        },
    });
}
