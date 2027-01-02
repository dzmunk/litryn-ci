'use strict';
// How many of `now`'s items from `nowFrom` on are the very ones of `was` from `wasFrom` on, and
// how many more, the two lists' last, are the very same.
window.litrynSameEnds = (was, now, wasFrom = 0, nowFrom = 0) => {
    const most = Math.min(was.length - wasFrom, now.length - nowFrom);
    let start = 0,
        end = 0;
    while (start < most && was[wasFrom + start] === now[nowFrom + start]) start++;
    while (end < most - start && was[was.length - 1 - end] === now[now.length - 1 - end]) end++;
    return [start, end];
};
// A reader of lists, each item by `read`. An edit's publication has nearly all the last one's
// units and rows, the very objects, frozen: what was read of one still holds. Those at the two
// ends are found at once, one between by itself; an item that isn't frozen is read each time.
window.litrynReadOnce = (read) => {
    const known = new WeakMap();
    let items = [],
        said = [];
    const one = (item) => {
        if (known.has(item)) return known.get(item);
        const own = read(item);
        if (Object.isFrozen(item)) known.set(item, own);
        return own;
    };
    return (now) => {
        const [start, end] = window.litrynSameEnds(items, now),
            between = now.slice(start, now.length - end),
            all = said.slice(0, start).concat(between.map(one), said.slice(said.length - end)),
            kept = between.every(Object.isFrozen);
        items = kept ? now : [];
        said = kept ? all : [];
        return all;
    };
};
