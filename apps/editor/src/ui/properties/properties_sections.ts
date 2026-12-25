// The sections Properties holds, in the order it shows them, each with the scopes of the subjects
// it applies to. In text, Text and Object sections load as parts of their own when first shown.
import { loadPart } from '../../state/code_parts';
import type { UiContext } from '../shell/context';
import { createCompositionProperties } from './composition_properties';
import { createDocumentProperties } from './document_properties';
import { createHeaderFooterProperties } from './header_footer_properties';
import { createLayerProperties } from './layer_properties';
import { createPageProperties } from './page_properties';
import { createPropertiesFrame, lazyComponent } from './properties_frame';

export function createProperties(ui: UiContext, why: HTMLElement[]) {
    return createPropertiesFrame(ui, [
        { scopes: ['page'], component: createPageProperties(ui) },
        { scopes: ['page'], component: createHeaderFooterProperties(ui) },
        { scopes: ['page'], component: createDocumentProperties(ui) },
        { scopes: ['page'], component: createCompositionProperties(ui) },
        { scopes: ['page'], component: createLayerProperties(ui) },
        {
            scopes: ['in-text'],
            component: lazyComponent(() =>
                loadPart(() => import('./in_text_properties')).then((m) =>
                    m.createInTextProperties(ui),
                ),
            ),
        },
        {
            scopes: ['made'],
            component: lazyComponent(() =>
                loadPart(() => import('./made_properties')).then((m) => m.createMadeProperties(ui)),
            ),
        },
        {
            scopes: ['text'],
            component: lazyComponent(() =>
                loadPart(() => import('./text_properties')).then((m) =>
                    m.createTextProperties(ui, why),
                ),
            ),
        },
        {
            scopes: ['group', 'object'],
            component: lazyComponent(() =>
                loadPart(() => import('./object_style')).then((m) => m.createObjectStyle(ui)),
            ),
        },
        {
            scopes: ['object'],
            component: lazyComponent(() =>
                loadPart(() => import('./object_properties')).then((m) =>
                    m.createObjectProperties(ui),
                ),
            ),
        },
        {
            scopes: ['group', 'object'],
            component: lazyComponent(() =>
                loadPart(() => import('./group_properties')).then((m) =>
                    m.createGroupProperties(ui),
                ),
            ),
        },
        {
            scopes: ['group', 'object', 'in-text'],
            component: lazyComponent(() =>
                loadPart(() => import('./object_wrap')).then((m) => m.createObjectWrap(ui)),
            ),
        },
    ]);
}
