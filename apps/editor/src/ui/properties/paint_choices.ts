// The paint choices of the box inspectors (LANGUAGE §5).
import { CLEAR, styledPart } from '../../edits/box_parts';
import { colorOf, paintOf, releaseColours } from '../../edits/paint_values';
import type {
    BoxCorner,
    BoxEdge,
    BoxField,
    BoxPaint,
    BoxValues,
    PublishingState,
} from '../../protocol';

/** A box's paint choices (LANGUAGE §5): none, the built-in colours and the document's colours
 * and gradients (a fill and every line take either); a paint written otherwise than by a name
 * shows as written; with `clear`, Clear takes the box's own paint away. */
export function paintChoices(
    select: HTMLSelectElement,
    graph: PublishingState | null,
    paint: BoxPaint | undefined,
    lead?: string,
    clear = false,
) {
    const option = (value: string, label = value) => {
        const o = document.createElement('option');
        o.value = value;
        o.textContent = label;
        select.append(o);
    };
    select.replaceChildren();
    // An action select's first entry chooses nothing.
    if (lead) option('', lead);
    if (clear) option(CLEAR, 'Clear');
    option('none', 'None');
    if (paint?.kind === 'written') option('', 'As written in Source');
    for (const name of ['black', 'white', 'paper', 'registration']) option(name);
    for (const { id } of releaseColours(graph?.values ?? [])) option(id);
    for (const v of graph?.values ?? []) if (colorOf(v.spelled) || paintOf(v.spelled)) option(v.id);
    select.value =
        !paint || paint.kind === 'none'
            ? 'none'
            : paint.kind === 'written'
              ? ''
              : (paint.name ?? graph?.values[paint.value ?? -1]?.id ?? '');
}

/** Marks each box control whose part the box takes from its object style (LANGUAGE §6), shown as
 * the style's until written on the box. */
export function markStyled(
    box: BoxValues | undefined,
    ...controls: [Element, BoxField, BoxEdge?, (BoxCorner | 'all')?][]
) {
    for (const [control, field, edge, corner] of controls)
        control.toggleAttribute('data-from-style', styledPart(box, field, edge, corner));
}
