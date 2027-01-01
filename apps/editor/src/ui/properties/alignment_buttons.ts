// Paragraph alignment in visual order. The Text toolbar shows the first four buttons
// and offers the remaining choices in its menu.
import { ALIGNMENTS } from '../../../host/protocol_constants.mjs';
import { ALIGNMENT_CHOICES } from '../../edits/typography_units';

const icons = [
    ['start', 'alStart'],
    ['center', 'alCenter'],
    ['end', 'alEnd'],
    ['justify', 'alJustify'],
    ['center-justify', 'alCJustify'],
    ['end-justify', 'alEJustify'],
    ['full-justify', 'alFull'],
    ['outside', 'alOutside'],
    ['inside', 'alInside'],
    ['left', 'alLeft'],
    ['right', 'alRight'],
] as const;

export const alignmentButtons = icons.map(([name, icon]) => {
    const choice = ALIGNMENT_CHOICES.find(({ value }) => ALIGNMENTS[Number(value)] === name)!;
    return { ...choice, name, icon };
});
