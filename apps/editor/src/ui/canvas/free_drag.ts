// What a drag of a free object's handle asks (EDITOR_APP "Objects in text"): the grip it holds,
// Shift and Alt, and the pointer's displacement in exact sixty-fourths of an inch. The session
// computes the object's new place and size exactly from its written values; the canvas draws the
// same box from its painted one while the drag runs.

/** Which edge a grip holds, across and down: 0 neither, 1 the left (top), 2 the right (bottom).
 * A drag of the box itself holds none: a move. */
export type Side = 0 | 1 | 2;
export interface Grip {
    across: Side;
    down: Side;
}
/** How Select takes a free object: by its place alone (a path, a call); by its width and height (a
 * drawn rectangle or ellipse, a group); by one length, its proportions kept (an image, an
 * artwork's use); or by its two ends (a drawn line). */
export type FreeMode = 'move' | 'size' | 'scale' | 'run';
export interface FreeDrag {
    grip: Grip;
    /** Alt: about the box's centre, the opposite grip moving as far the other way. */
    centred: boolean;
    /** Shift: its proportions kept (a line its direction). */
    proportional: boolean;
    dx: number;
    dy: number;
}
export type Box = { x: number; y: number; width: number; height: number };
/** A line's two ends, its start and the end its `to` reaches. */
export type Run = { x1: number; y1: number; x2: number; y2: number };

/** The grips of a box, each named for its compass point, with its cursor. */
export const GRIPS: readonly (Grip & { name: string; cursor: string })[] = [
    { name: 'nw', across: 1, down: 1, cursor: 'nwse-resize' },
    { name: 'n', across: 0, down: 1, cursor: 'ns-resize' },
    { name: 'ne', across: 2, down: 1, cursor: 'nesw-resize' },
    { name: 'e', across: 2, down: 0, cursor: 'ew-resize' },
    { name: 'se', across: 2, down: 2, cursor: 'nwse-resize' },
    { name: 's', across: 0, down: 2, cursor: 'ns-resize' },
    { name: 'sw', across: 1, down: 2, cursor: 'nesw-resize' },
    { name: 'w', across: 1, down: 0, cursor: 'ew-resize' },
];

/** The grips a mode offers: a box's eight, a line's two ends, none for a move alone. */
export function gripsOf(mode: FreeMode) {
    if (mode === 'move') return [];
    return mode === 'run' ? GRIPS.filter((g) => g.name === 'nw' || g.name === 'se') : GRIPS;
}

/** The mode of an object painted `data-free` as `painted`, its command read as `command` (none
 * while the objects in text are unread). */
export function freeMode(painted: string | null, command: string | undefined): FreeMode {
    if (painted !== 'size') return 'move';
    if (command === 'line') return 'run';
    if (command === undefined || ['rectangle', 'ellipse', 'group'].includes(command)) return 'size';
    return 'scale';
}

/** The drag's word for the session: the grip across in bits 0–1 and down in bits 2–3, Alt in bit
 * 4, Shift in bit 5; a move is 0. An image or a use keeps its proportions unasked: its Shift is
 * the session's own. */
export function dragWord(drag: FreeDrag, mode: FreeMode) {
    const { across, down } = drag.grip;
    if (!across && !down) return 0;
    const proportional = drag.proportional && mode !== 'scale';
    return across | (down << 2) | (drag.centred ? 16 : 0) | (proportional ? 32 : 0);
}

/** The displacement sent: a grip holding no edge across (down) takes none across (down). */
export function sentDisplacement(drag: FreeDrag) {
    const moved = !drag.grip.across && !drag.grip.down;
    return {
        dx: moved || drag.grip.across ? drag.dx : 0,
        dy: moved || drag.grip.down ? drag.dy : 0,
    };
}

/** The box a drag draws: the held edges displaced (and with Alt their opposites the other way),
 * the proportions kept with Shift (or always, for `scale`) by the larger of the two scales, about
 * the opposite grip or the centre; an edge dragged past its opposite turns the box over, which
 * stays drawn with a positive width and height. */
export function draggedBox(box: Box, drag: FreeDrag, mode: FreeMode): Box {
    const dx = drag.dx / 64,
        dy = drag.dy / 64;
    const { across, down } = drag.grip;
    if (!across && !down) return { ...box, x: box.x + dx, y: box.y + dy };
    // Signed extents from the fixed side (or the centre, with Alt), before proportions.
    const half = drag.centred ? 2 : 1;
    const grown = (side: Side, extent: number, d: number) =>
        side === 2 ? extent + d * half : side === 1 ? extent - d * half : extent;
    let w = grown(across, box.width, dx),
        h = grown(down, box.height, dy);
    if (drag.proportional || mode === 'scale') {
        const fw = across && box.width ? w / box.width : null,
            fh = down && box.height ? h / box.height : null;
        const m = Math.max(Math.abs(fw ?? 0), Math.abs(fh ?? 0));
        w = across ? Math.sign(w) * m * box.width : m * box.width;
        h = down ? Math.sign(h) * m * box.height : m * box.height;
    }
    // Each axis placed from its fixed side; an axis no grip holds stays centred on its centre.
    const place = (side: Side, start: number, extent: number, size: number) => {
        if (!side || drag.centred) {
            const centre = start + extent / 2;
            return [centre - Math.abs(size) / 2, Math.abs(size)];
        }
        const fixed = side === 2 ? start : start + extent;
        const far = side === 2 ? fixed + size : fixed - size;
        return [Math.min(fixed, far), Math.abs(size)];
    };
    const [x, width] = place(across, box.x, box.width, w),
        [y, height] = place(down, box.y, box.height, h);
    return { x: x!, y: y!, width: width!, height: height! };
}

/** A line's ends after a drag: the end held (its start `nw`, its end `se`) displaced, with Alt the
 * other end the other way, with Shift along its own direction alone; the box moves both. */
export function draggedRun(run: Run, drag: FreeDrag): Run {
    const dx = drag.dx / 64,
        dy = drag.dy / 64;
    const { across, down } = drag.grip;
    if (!across && !down)
        return { x1: run.x1 + dx, y1: run.y1 + dy, x2: run.x2 + dx, y2: run.y2 + dy };
    const end = across === 2 || down === 2;
    let [mx, my] = end ? [dx, dy] : [-dx, -dy];
    if (drag.proportional) {
        // Along the line: its displacement projected on its direction.
        const vx = run.x2 - run.x1,
            vy = run.y2 - run.y1,
            length = vx * vx + vy * vy;
        const k = length ? (mx * vx + my * vy) / length : 0;
        [mx, my] = [k * vx, k * vy];
    }
    // `m` lengthens the run from its start: the end moves by it, or with Alt both ends half each.
    if (drag.centred) return { x1: run.x1 - mx, y1: run.y1 - my, x2: run.x2 + mx, y2: run.y2 + my };
    return end
        ? { ...run, x2: run.x2 + mx, y2: run.y2 + my }
        : { ...run, x1: run.x1 - mx, y1: run.y1 - my };
}

/** Whether a box or a run has no extent left: a sixty-fourth's half rounds to none. */
export const vanishedBox = (b: Box) => b.width * 64 < 0.5 || b.height * 64 < 0.5;
export const vanishedRun = (r: Run) =>
    Math.abs(r.x2 - r.x1) * 64 < 0.5 && Math.abs(r.y2 - r.y1) * 64 < 0.5;
