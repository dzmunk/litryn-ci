// A field for one length, in any unit Litryn writes: its value shows its unit, and a bare number
// typed is in that unit, else in the one of the lengths beside it, else in points.
import { bareUnit, LENGTH_UNITS } from '../../edits/pages';
import { numberField } from '../kit/number_field';

type Options = Omit<Parameters<typeof numberField>[0], 'unit' | 'units' | 'bareUnit'>;

export const lengthField = (options: Options, beside: () => readonly string[] = () => []) =>
    numberField({
        ...options,
        units: LENGTH_UNITS,
        bareUnit: (shown) => bareUnit(shown, ...beside()),
    });
