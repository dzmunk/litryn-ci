// A spread's pages stand side by side by their place in CSS pixels, which native output writes on
// each spread page's section for the pages unscaled (src/text_svg.c, `--spread-left` and its
// kin). Every part of that place is a sum of page sizes, so it scales with the pages: shown at
// another zoom, a spread keeps its pages at the spine, tops level.

/** Each section's place as written, and as last scaled here: an update that writes the section
 * again gives a new place to scale. */
const written = new WeakMap<Element, { place: string; scaled: string }>();

/** Scales the place of a page's `section` in its spread to `zoom`, if it stands in one. */
export function scaleSpread(section: Element, zoom: number) {
    if (!section.hasAttribute('data-spread')) return;
    const style = section.getAttribute('style') ?? '';
    const known = written.get(section);
    const place = known && known.scaled === style ? known.place : style;
    const scaled = place.replace(
        /(--spread-[a-z]+:)(-?[0-9.]+(?:e-?[0-9]+)?)px/g,
        (_, name: string, px: string) => `${name}${Number(px) * zoom}px`,
    );
    written.set(section, { place, scaled });
    if (scaled !== style) section.setAttribute('style', scaled);
}
