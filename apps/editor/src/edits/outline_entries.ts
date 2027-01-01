// The Outline's entries as the session's `outline` reply lists them, and an entry of one reading
// found in a later one: a row pressed while a change is on its way names it there.
import type { Text } from '@codemirror/state';
import { say } from '../messages/say';
import { altText, type FigureWritten } from './figure_settings';

/** A heading, a figure or a table: `source` is its call, `reveal` what shows it. */
export type OutlineEntry = FigureWritten & {
    kind: 'heading' | 'figure' | 'table';
    level: number;
    number: string;
    title: string;
    label: string;
    story: string;
    reading: boolean;
    numbered: boolean;
    generated: boolean;
    source: [number, number];
    reveal: [number, number];
    pictureless?: boolean;
    file?: string;
};

interface OutlineReference {
    kind: 'ref' | 'link';
    label: string;
    url: boolean;
    source: [number, number];
    target: [number, number];
}

export interface Outline {
    available: boolean;
    entries: OutlineEntry[];
    references: OutlineReference[];
}

/** What an entry's row says. */
export function entryLabel(e: OutlineEntry) {
    if (e.pictureless)
        return [e.number, e.title, say('outline.no-picture')].filter(Boolean).join(' · ');
    const named = { heading: 'Untitled', figure: altText(e.alt) || 'Figure', table: 'Table' };
    return [e.number, e.title || named[e.kind]].filter(Boolean).join(' ');
}

/** Where the place `at` of `before` stands in `after`, which another text has taken the place of
 * one stretch in: null inside that. */
function placeIn(before: string, after: string, at: number) {
    const least = Math.min(before.length, after.length);
    let same = 0;
    while (same < least && before[same] === after[same]) ++same;
    let rest = 0;
    while (rest < least - same && before.at(-1 - rest) === after.at(-1 - rest)) ++rest;
    if (at >= before.length - rest) return at + after.length - before.length;
    return at <= same ? at : null;
}

/** The entries whose call starts at `at`: a command makes several. */
const madeAt = (outline: Outline, kind: string, at: number | null) =>
    outline.entries.filter((e) => e.kind === kind && e.source[0] === at);

/** The entry `pressed`, listed by `seen` for the source `before`, in the outline `now` of the
 * source `after`: the one with its id, else the one its call makes where the change left that.
 * Undefined where neither is there. */
export function entryNow(
    pressed: OutlineEntry,
    [seen, before]: [Outline, Text],
    [now, after]: [Outline, Text],
) {
    if (seen === now) return pressed;
    const named = pressed.label && now.entries.find((e) => e.label === pressed.label);
    if (named) return named;
    const { kind, source } = pressed;
    const at = placeIn(before.toString(), after.toString(), source[0]);
    return madeAt(now, kind, at)[madeAt(seen, kind, source[0]).indexOf(pressed)];
}

export const within = (range: [number, number], at: number) => range[0] <= at && at <= range[1];

/** The innermost of `entries` whose source holds `at`. */
export const innermost = (entries: readonly OutlineEntry[], at: number) =>
    entries
        .filter((e) => within(e.source, at))
        .sort((a, b) => a.source[1] - a.source[0] - (b.source[1] - b.source[0]))[0];

/** The figures with a picture among a story's `entries`, in order. */
export const pictures = (entries: readonly OutlineEntry[], story: string) =>
    entries.filter((e) => e.kind === 'figure' && !e.pictureless && e.story === story);

/** Where an entry of the story shown as `story` stands, in words. */
export const standing = (entry: OutlineEntry, story: string) =>
    `${entry.kind === 'heading' ? 'In' : 'Follows text in'} story ${story}${entry.reading ? '' : ', outside the reading order (no numbers, no outline entry in output)'}`;
