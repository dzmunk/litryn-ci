// How the interface spells a paint a person reads.

/** A paint as a panel shows it: an sRGB record as the same colour's `#rrggbb`, which reads whole
 * and needs no knowledge of the source; any other value as written. */
export function readablePaint(spelled: string): string {
    const rgb = /^\(\s*r:\s*(\d{1,3}),\s*g:\s*(\d{1,3}),\s*b:\s*(\d{1,3})\s*\)$/.exec(spelled);
    const parts = rgb?.slice(1).map(Number);
    if (!parts || parts.some((part) => part > 255)) return spelled;
    return `#${parts.map((part) => part.toString(16).padStart(2, '0')).join('')}`;
}
