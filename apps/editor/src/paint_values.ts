/** A colour value's screen channels from its spelling: an sRGB record, "(r: 180, g: 80, b: 40)",
 * or a print colour with its preview after it, "(c: 80%, m: 10%, y: 0%, k: 20%) #29b8cc" or
 * "(spot: \"Harbour Blue\") 40% #93c9f5" (LANGUAGE_12 §5); null for any other value. */
export function colorOf(spelled: string): [number, number, number] | null {
    const m = /^\(r: (\d+), g: (\d+), b: (\d+)\)$/.exec(spelled);
    if (m) return [Number(m[1]), Number(m[2]), Number(m[3])];
    const preview = /^(?:\(|registration ).* #([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/.exec(
        spelled,
    );
    return preview
        ? ([1, 2, 3].map((k) => parseInt(preview[k]!, 16)) as [number, number, number])
        : null;
}

/** What paints a swatch of a colour or gradient value, as CSS; null for any other value. A
 * gradient's spelling is CSS already, "linear-gradient(0deg, #1f4e79 0%, #decba4 100%)". */
export function paintOf(spelled: string): string | null {
    const rgb = colorOf(spelled);
    if (rgb) return `rgb(${rgb.join(' ')})`;
    return /^(linear|radial)-gradient\(.*\)$/.test(spelled) ? spelled : null;
}
