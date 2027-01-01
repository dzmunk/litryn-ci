/** A colour value's screen channels from its spelling: an sRGB colour, "#b45028", or a print colour with its preview after it, "(c: 80%, m: 10%, y: 0%, k: 20%) #29b8cc" or
 * "(spot: \"Harbour Blue\") 40% #93c9f5" (LANGUAGE §5); null for any other value. */
export function colorOf(spelled: string): [number, number, number] | null {
    const preview = /^(?:(?:\(|registration ).* )?#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/.exec(
        spelled,
    );
    return preview
        ? ([1, 2, 3].map((k) => parseInt(preview[k]!, 16)) as [number, number, number])
        : null;
}

/** A colour's screen channels typed as `#rrggbb`; null for anything else. */
export function hexChannels(typed: string): number[] | null {
    const hex = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(typed.trim());
    return hex && hex.slice(1).map((channel) => parseInt(channel, 16));
}

/** A paint given in its field, as the document writes it: a colour's digits in small letters. */
export function writtenPaint(value: string): string {
    return hexChannels(value) ? value.trim().toLowerCase() : value;
}

/** What paints a swatch of a colour or gradient value, as CSS; null for any other value. A
 * gradient's spelling is CSS already, "linear-gradient(0deg, #1f4e79 0%, #decba4 100%)". */
export function paintOf(spelled: string): string | null {
    const rgb = colorOf(spelled);
    if (rgb) return `rgb(${rgb.join(' ')})`;
    return /^(linear|radial)-gradient\(.*\)$/.test(spelled) ? spelled : null;
}

/** The colours the release itself declares (LANGUAGE §3 "Names"), each with its screen colour. */
const RELEASE_COLOURS: readonly (readonly [string, string])[] = [
    ['red', 'rgb(255 0 0)'],
    ['green', 'rgb(0 255 0)'],
    ['blue', 'rgb(0 0 255)'],
    ['cyan', 'rgb(0 255 255)'],
    ['magenta', 'rgb(255 0 255)'],
    ['yellow', 'rgb(255 255 0)'],
    ['gray', 'rgb(128 128 128)'],
];

/** The release's colours a document can name: all it declares no value of that name for. */
export function releaseColours(values: readonly { id: string }[]): { id: string; paint: string }[] {
    return RELEASE_COLOURS.filter(([id]) => !values.some((v) => v.id === id)).map(
        ([id, paint]) => ({ id, paint }),
    );
}
