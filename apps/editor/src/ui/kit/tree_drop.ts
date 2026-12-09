// Where a row dragged over a tree row lands: before it, after it, or into it (when the target
// holds children), from the pointer's height in the row.

export type DropPosition = 'before' | 'after' | 'into';

/** `y` is the pointer's offset from the row's top, `height` the row's height. A row that can
 * hold children takes the middle half as "into"; otherwise the row splits at its middle. */
export function dropPosition(y: number, height: number, canHold: boolean): DropPosition {
    if (canHold) {
        if (y < height / 4) return 'before';
        if (y >= (height * 3) / 4) return 'after';
        return 'into';
    }
    return y < height / 2 ? 'before' : 'after';
}
