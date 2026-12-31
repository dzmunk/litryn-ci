// A free line in text dragged to run across, down, up or left (LANGUAGE "Objects in text", 3310:
// written alone it must run right of and below its start) is written as the language asks, held in
// a `\group(width:, height:)` sized to it: the group takes the line's place in the text (its
// `anchor`, `x`, `y` and wrap), the line inside it keeps its own look (stroke, id, alt) and runs
// from where the drag left its start to where it left its end. A line already right of and below
// its start never comes here. Lengths are read and written in the units the line writes them in,
// what the drag moved in whole steps of its unit (EDITING "Written source").
import { refusal } from '../messages/say.ts';

/** How far the drag moved the line's start and its end, in inches. */
export interface LineMove {
    sx: number;
    sy: number;
    ex: number;
    ey: number;
}

const PER_INCH: Record<string, number> = { in: 1, mm: 25.4, cm: 2.54, pt: 72, pc: 6 };
/** The step a dragged length goes to, in its unit. */
const STEP: Record<string, number> = { in: 0.01, mm: 0.5, cm: 0.05, pt: 1, pc: 0.1 };
type Length = { inches: number; unit: string };
const LENGTH = /^(-?(?:\d+\.?\d*|\.\d+))(in|mm|cm|pt|pc)$/;

/** A written length as inches and its unit, or null when it is not a plain length. */
function length(written: string | null | undefined) {
    const found = LENGTH.exec((written ?? '').replace(/\s+/g, ''));
    return found ? { inches: Number(found[1]) / PER_INCH[found[2]!]!, unit: found[2]! } : null;
}

/** `inches` at the nearest step of `unit`. */
const settled = (inches: number, unit: string) => {
    const step = STEP[unit]! / PER_INCH[unit]!;
    return Math.round(inches / step) * step;
};

/** Where a line from `start`, running `run`, starts and how far it runs once its start went `from`
 * and its end `to`: what moved at its unit's nearest step, an end that stood standing still; none
 * where it runs within `least`, the stroke's width, of straight along the other side. */
function dragged(start: Length, run: Length, from: number, to: number, least: number) {
    const at = from ? settled(start.inches + from, start.unit) : start.inches;
    const runs = run.inches + to - from;
    if (Math.abs(runs) < least) return { at, along: 0 };
    return { at, along: to ? settled(runs, run.unit) : start.inches + run.inches - at };
}

/** `inches` written in `unit`, to a thousandth of it. */
function spelled(inches: number, unit: string) {
    const value = Math.round(inches * PER_INCH[unit]! * 1000) / 1000;
    return `${Object.is(value, -0) ? 0 : value}${unit}`;
}

/** The named lengths of a point value `(x: …, y: …)`, or null. */
function point(written: string | null | undefined) {
    const found = /^\(\s*x\s*:\s*([^,()]+?)\s*,\s*y\s*:\s*([^,()]+?)\s*\)$/.exec(written ?? '');
    const x = length(found?.[1]),
        y = length(found?.[2]);
    return x && y ? { x, y } : null;
}

/** The stroke's width written plainly in it, else the default line's 1pt. */
function strokeWidth(written: string | null | undefined) {
    const found = /(?:^\(|,)\s*width\s*:\s*([^,()]+?)\s*(?:,|\)$)/.exec(written ?? '');
    return length(found?.[1])?.inches ?? 1 / 72;
}

const PLACE = (name: string) =>
    name === 'anchor' || name === 'x' || name === 'y' || name.startsWith('wrap');

/** The options of a `\line(…)` call as written, by name (a flag's value null); null when the
 * call is not one line call with its options closed. */
export function lineOptions(call: string): [string, string | null][] | null {
    const head = /^\\line\(/.exec(call);
    if (!head) return null;
    const parts: string[] = [];
    let depth = 0,
        start = head[0].length,
        quoted = false;
    for (let i = start; i < call.length; ++i) {
        const c = call[i];
        if (quoted) {
            if (c === '\\') ++i;
            else if (c === '"') quoted = false;
        } else if (c === '"') quoted = true;
        else if (c === '(') ++depth;
        else if (c === ')' && depth > 0) --depth;
        else if (c === ')' || (c === ',' && depth === 0)) {
            parts.push(call.slice(start, i).trim());
            start = i + 1;
            if (c === ')') return call.slice(i + 1).trim() ? null : named(parts);
        }
    }
    return null;
}

const named = (parts: string[]): [string, string | null][] | null => {
    const options: [string, string | null][] = [];
    for (const part of parts.filter((p) => p)) {
        const found = /^([A-Za-z][A-Za-z0-9-]*)\s*(?::\s*([\s\S]*))?$/.exec(part);
        if (!found) return null;
        options.push([found[1]!, found[2]?.trim() ?? null]);
    }
    return options;
};

/**
 * The source of the free line written as `call` (`\line(…)`), moved by `move`, held in a group
 * sized to it. Refused (the line's own message) where the line
 * writes a length that is not a plain one: it is changed in Source then.
 */
export function lineInGroup(call: string, move: LineMove) {
    const options = lineOptions(call);
    if (!options) throw refusal('canvas.line-turned');
    const value = (name: string) => options.find(([n]) => n === name)?.[1];
    const to = point(value('to'));
    const unwritten = to && { inches: 0, unit: to.x.unit };
    const x = value('x') === undefined ? unwritten : length(value('x'));
    const y = value('y') === undefined ? unwritten : length(value('y'));
    if (!to || !x || !y || value('anchor')?.trim() !== 'free') throw refusal('canvas.line-turned');
    const unit = to.x.unit;
    const least = strokeWidth(value('stroke'));
    const { at: startX, along: vx } = dragged(x, to.x, move.sx, move.ex, least),
        { at: startY, along: vy } = dragged(y, to.y, move.sy, move.ey, least);
    // Each side the line takes, or the stroke's width where it runs straight along the other.
    const side = (v: number) => {
        const flat = Math.abs(v) < least;
        const size = flat ? least : Math.abs(v);
        const inside = (v < 0 ? -v : 0) + (flat ? least / 2 : 0);
        return { size, inside };
    };
    const across = side(vx),
        down = side(vy);
    const left = startX - across.inside,
        top = startY - down.inside;
    const written = (name: string, v: string | null) => (v === null ? name : `${name}: ${v}`);
    const group = [
        'anchor: free',
        `x: ${spelled(left, x.unit)}`,
        `y: ${spelled(top, y.unit)}`,
        ...options
            .filter(([n]) => PLACE(n) && n !== 'anchor' && n !== 'x' && n !== 'y')
            .map(([n, v]) => written(n, v)),
        `width: ${spelled(across.size, unit)}`,
        `height: ${spelled(down.size, unit)}`,
    ];
    const line = [
        ...options.filter(([n]) => !PLACE(n) && n !== 'to').map(([n, v]) => written(n, v)),
        `x: ${spelled(across.inside, unit)}`,
        `y: ${spelled(down.inside, unit)}`,
        `to: (x: ${spelled(vx, unit)}, y: ${spelled(vy, unit)})`,
    ];
    return `\\group(${group.join(', ')}){\\line(${line.join(', ')})}`;
}
