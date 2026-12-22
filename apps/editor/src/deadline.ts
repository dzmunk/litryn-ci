// One deadline covers the headers and body of a read. Sequential parts of a
// stream share its controller, but each owns its timer only while being read.
export type Schedule = (ms: number, expire: () => void) => () => void;

const scheduleTimer: Schedule = (ms, expire) => {
    const timer = setTimeout(expire, ms);
    return () => clearTimeout(timer);
};

export async function readWithDeadline<T>(
    ms: number,
    read: (signal: AbortSignal) => Promise<T>,
    schedule: Schedule = scheduleTimer,
    controller = new AbortController(),
) {
    const cancel = schedule(ms, () =>
        controller.abort(new DOMException('The request timed out', 'TimeoutError')),
    );
    try {
        return await read(controller.signal);
    } finally {
        cancel();
    }
}
