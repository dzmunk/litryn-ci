import assert from 'node:assert/strict';

// A reader module as the tests drive it: each successful load makes the generation every later
// query names, and retire retires that generation (OUTPUT, loads of changed runs). The module's own
// exports, memory and allocator pass through, so a test still sees exactly what the module answers
// for a generation, including refusals once it is retired.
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

// What a range highlights on each of `pages` pages, as the module answers: the visits, and the
// patches, each its frame (-1: none), whether it is bent, and its corners.
export function highlight(module, anchor, focus, pages) {
    return Array.from({ length: pages }, (_, page) => {
        assert.equal(module._litryn_edit_highlight(anchor, focus, page), 0);
        return {
            visits: BigInt(module._litryn_inspection_visits()),
            patches: Array.from({ length: module._litryn_edit_patch_count() }, (_, i) =>
                [8, 9, 0, 1, 2, 3, 4, 5, 6, 7].map((field) =>
                    BigInt.asIntN(64, module._litryn_edit_patch_field(i, field)),
                ),
            ),
        };
    });
}

// The same as test_highlight_write (test_native_highlight.h) writes a native index's.
export const highlightNumbers = (pages) =>
    pages.flatMap(({ visits, patches }) => [BigInt(patches.length), visits, ...patches.flat()]);

// An upright patch as `highlight` gives it.
export const uprightPatch = (frame, left, top, right, bottom) =>
    [frame, 0, left, top, right, top, right, bottom, left, bottom].map(BigInt);
