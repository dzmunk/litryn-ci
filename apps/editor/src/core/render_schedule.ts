// Makes acknowledged render work eligible. The owner pump decides when it may
// run; this class grants no source acknowledgement or publication authority.
type RenderClock = {
    now: () => number;
    set: (run: () => void, ms: number) => number;
    clear: (id: number) => void;
};
export class RenderSchedule {
    private quiet = 0;
    private maximum = 0;
    private previous = -Infinity;
    private clock: RenderClock;
    private eligible: () => void;
    constructor(clock: RenderClock, eligible: () => void) {
        this.clock = clock;
        this.eligible = eligible;
    }
    get pending() {
        return this.quiet !== 0 || this.maximum !== 0;
    }
    /** Whether a request now would make the render eligible at once (no render owed and none
     * requested within the coalescing window). */
    isolated() {
        return !this.pending && this.clock.now() - this.previous > 64;
    }
    request(immediate = false) {
        const now = this.clock.now(),
            isolated = now - this.previous > 64;
        this.previous = now;
        if (immediate) {
            this.consume();
            this.eligible();
            return;
        }
        this.clock.clear(this.quiet);
        this.quiet = this.clock.set(
            () => {
                this.consume();
                this.eligible();
            },
            isolated ? 0 : 16,
        );
        if (!this.maximum)
            this.maximum = this.clock.set(() => {
                this.consume();
                this.eligible();
            }, 64);
    }
    consume() {
        this.clock.clear(this.quiet);
        this.clock.clear(this.maximum);
        this.quiet = this.maximum = 0;
    }
    reset() {
        this.consume();
        this.previous = -Infinity;
    }
}
