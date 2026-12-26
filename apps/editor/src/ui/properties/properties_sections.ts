// The sections Properties holds, in the order it shows them, each with the scopes of the subjects
// it applies to. The document's Composition and the In text, Text and Object sections load as parts
// of their own when first shown.
import { loadPart } from '../../state/code_parts';
import type { UiContext } from '../shell/context';
import { createDocumentProperties } from './document_properties';
import type { PropertiesScope } from './frame_facts';
import { createHeaderFooterProperties } from './header_footer_properties';
import { createLayerProperties } from './layer_properties';
import { createPageProperties } from './page_properties';
import { createPropertiesFrame, lazyComponent } from './properties_frame';

/** The sections for `scopes` that `create` makes of a part, which loads when they first show. */
const part = <T>(
    scopes: readonly PropertiesScope[],
    load: () => Promise<T>,
    create: (loaded: T) => { readonly root: HTMLElement; destroy(): void },
) => ({ scopes, component: lazyComponent(() => loadPart(load).then(create)) });

export function createProperties(ui: UiContext, why: HTMLElement[]) {
    return createPropertiesFrame(ui, [
        { scopes: ['page'], component: createPageProperties(ui) },
        { scopes: ['page'], component: createHeaderFooterProperties(ui) },
        { scopes: ['page'], component: createDocumentProperties(ui) },
        part(
            ['page'],
            () => import('./composition_properties'),
            (m) => m.createCompositionProperties(ui),
        ),
        { scopes: ['page'], component: createLayerProperties(ui) },
        part(
            ['in-text'],
            () => import('./in_text_properties'),
            (m) => m.createInTextProperties(ui),
        ),
        part(
            ['made'],
            () => import('./made_properties'),
            (m) => m.createMadeProperties(ui),
        ),
        part(
            ['text'],
            () => import('./text_properties'),
            (m) => m.createTextProperties(ui, why),
        ),
        part(
            ['group', 'object'],
            () => import('./object_style'),
            (m) => m.createObjectStyle(ui),
        ),
        part(
            ['object'],
            () => import('./object_properties'),
            (m) => m.createObjectProperties(ui),
        ),
        part(
            ['group', 'object'],
            () => import('./group_properties'),
            (m) => m.createGroupProperties(ui),
        ),
        part(
            ['group', 'object', 'in-text'],
            () => import('./object_wrap'),
            (m) => m.createObjectWrap(ui),
        ),
    ]);
}
