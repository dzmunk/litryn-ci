import assert from 'node:assert/strict';
import { RenderSchedule } from '../apps/editor/src/core/render_schedule.ts';
let now = 0,
    next = 1,
    notifications = 0;
const timers = new Map();
const clock = {
    now: () => now,
    set: (run, ms) => {
        const id = next++;
        timers.set(id, { run, at: now + ms });
        return id;
    },
    clear: (id) => timers.delete(id),
};
const schedule = new RenderSchedule(clock, () => notifications++);
function advance(to) {
    for (;;) {
        const entries = [...timers]
            .filter(([, t]) => t.at <= to)
            .sort((a, b) => a[1].at - b[1].at || a[0] - b[0]);
        if (!entries.length) break;
        const [id, t] = entries[0];
        timers.delete(id);
        now = t.at;
        t.run();
    }
    now = to;
}
assert(schedule.isolated(), 'Nothing requested: a render would be eligible at once');
schedule.request();
assert(schedule.pending);
assert(!schedule.isolated());
advance(0);
assert.equal(notifications, 1);
assert.equal(timers.size, 0, 'An isolated acknowledgement has no fixed delay');
now = 10;
assert(!schedule.isolated(), 'A request within 64 ms of the last one coalesces');
schedule.request();
for (const time of [20, 30, 40, 50, 60, 70]) {
    advance(time);
    schedule.request();
    assert(timers.size <= 2);
}
advance(74);
assert.equal(notifications, 2, 'Continuous acknowledgements cannot extend the 64ms deadline');
assert.equal(timers.size, 0);
now = 80;
schedule.request();
advance(95);
assert.equal(notifications, 2);
advance(96);
assert.equal(notifications, 3, 'A burst tail becomes eligible after 16ms');
schedule.request();
schedule.consume();
advance(200);
assert.equal(notifications, 3, 'Starting native work cancels both pending timers');
schedule.request();
schedule.request(true);
assert.equal(notifications, 4);
assert(!schedule.pending);
advance(300);
assert.equal(notifications, 4);
schedule.request();
schedule.reset();
advance(500);
assert.equal(notifications, 4, 'Document replacement retires pending scheduling');
schedule.request();
advance(500);
assert.equal(notifications, 5);
console.log(
    'PASS prompt isolated render, bounded trailing/max coalescing, consume and document reset',
);
