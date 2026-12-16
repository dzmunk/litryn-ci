// The SDK and GUI speak a justification range's part as its exact source value, a Ratio such as
// '75%' (word spacing, whole percents), '99.9999%' (glyph scaling, to 0.0001%) or '-0.4%' (letter
// spacing, signed, to 0.01%). The wire carries the part's absolute signed value in its unit: whole
// percents, parts per million, hundredths of a percent. A value finer than its unit refuses, never
// rounds; native planners own the admitted ranges.
import { RANGES } from './protocol_constants.mjs';

// Each part's unit per percent, from the engine's unit per one (RANGES).
const PARTS = Object.freeze(
    Object.fromEntries(
        Object.entries(RANGES).flatMap(([range, { unit }]) =>
            ['min', 'desired', 'max'].map((part) => [`${range}.${part}`, BigInt(unit / 100)]),
        ),
    ),
);
const WIRE_MAXIMUM = 2000000n;
/** The wire integer for one composition value, or null when it is not exactly representable. */
export function compositionWireValue(field, value) {
    if (!Object.hasOwn(PARTS, field))
        return Number.isInteger(value) && value >= 0 && value <= 1000000 ? value : null;
    if (typeof value !== 'string' || !value.endsWith('%')) return null;
    const m = /^(-?)(\d{1,7})(?:\.(\d{1,12}))?$/.exec(value.slice(0, -1));
    if (!m) return null;
    const digits = m[3] ?? '',
        denominator = 10n ** BigInt(digits.length),
        scaled = BigInt(m[2] + digits) * PARTS[field];
    if (scaled % denominator !== 0n || scaled / denominator > WIRE_MAXIMUM) return null;
    const magnitude = scaled / denominator;
    return Number(m[1] && magnitude ? -magnitude : magnitude);
}
/** The exact source value of one part's wire integer: whole percents, ppm or hundredths. */
export function compositionPartValue(field, wire) {
    const unit = PARTS[field];
    if (unit === undefined) throw Error('Not a range part');
    const v = BigInt(wire),
        magnitude = v < 0n ? -v : v,
        whole = magnitude / unit,
        fraction =
            unit === 1n
                ? ''
                : String(magnitude % unit)
                      .padStart(String(unit).length - 1, '0')
                      .replace(/0+$/, '');
    return `${v < 0n ? '-' : ''}${whole}${fraction ? `.${fraction}` : ''}%`;
}
