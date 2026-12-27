// What the canvas forgets of the choice it holds when it is drawn on another graph (overlay.ts): a
// new document all of it. An object with no id is `#N` of one revision: after the tree changes
// shape, N may be another object, so that choice is dropped; an id-less frame's `@frameN` likewise,
// once an id-less one is written before it.
import { ordinalKey, ordinalShape, treeShape } from '../../edits/geometry';
import type { CanvasContext, Gestures } from './installation';

/** What the choice was last kept for: the document, its tree's shape and its ordinal names'. */
type ChoiceSeen = { document: string; shape: string; ordinals: string };

/** Forgets of the choice `g` holds what the graph of `context` no longer proves; `seen` follows. */
export function forgetChoice(g: Gestures, seen: ChoiceSeen, context: CanvasContext) {
    if (seen.document !== context.document) {
        g.selected = g.focusFrame = '';
        delete g.focusFree;
        delete g.keyboard;
        seen.document = context.document;
    }
    const shape = treeShape(context.graph);
    if (shape !== seen.shape || (g.selected.startsWith('#') && context.selected !== g.selected)) {
        if (g.selected.startsWith('#')) g.selected = '';
        if (g.focusFrame.startsWith('#')) g.focusFrame = '';
        if (g.keyboard?.key.startsWith('#')) delete g.keyboard;
        seen.shape = shape;
    }
    const numbered = ordinalShape(context.graph);
    if (numbered !== seen.ordinals || (ordinalKey(g.selected) && context.selected !== g.selected)) {
        if (ordinalKey(g.selected)) g.selected = '';
        if (ordinalKey(g.focusFrame)) g.focusFrame = '';
        if (g.keyboard && ordinalKey(g.keyboard.key)) delete g.keyboard;
        seen.ordinals = numbered;
    }
}
