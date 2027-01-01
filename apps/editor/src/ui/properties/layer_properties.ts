// Properties › Layers with nothing selected: each document layer, top first, and whether it is
// left out of output (`non-printing:`), one Undo step per change. Showing and locking a layer stay
// in the Layers panel: they are this workspace's, not the document's.
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import { type KitSwitch, switchControl } from '../kit/switch';
import { tooltip } from '../kit/tooltip';
import type { UiContext } from '../shell/context';
import { type LayerFacts, layerFacts, sameLayers } from './layer_facts';

interface LayerProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

/** One layer's row: its Non-printing switch, named by the layer. */
function layerRow(
    ui: UiContext,
    layer: LayerFacts['layers'][number],
    document: string,
    error: HTMLElement,
) {
    const row = make('div', 'properties__layer');
    row.dataset.documentLayer = layer.name;
    const toggle: KitSwitch = switchControl({
        label: `${layer.name} non-printing`,
        checked: layer.nonPrinting,
        test: 'document-layers.non-printing',
        onChange: (on) => {
            error.textContent = '';
            void ui.commands
                .run('document.set-layer-printing', {
                    layer: layer.name,
                    nonPrinting: on,
                    document,
                })
                .then((outcome) => {
                    if (outcome.kind !== 'refused') return;
                    toggle.checked = layer.nonPrinting;
                    error.textContent = outcome.reason;
                });
        },
    });
    tooltip(
        toggle,
        'Non-printing: its content lays out and shows here, and is left out of every export and every tag.',
    );
    row.append(toggle);
    return row;
}

export function createLayerProperties(ui: UiContext): LayerProperties {
    const root = make('div', 'properties');
    const section = panelSection({ title: 'Layers', test: 'document-layers.properties' });
    const list = make('div', 'properties__layers');
    const error = make('p', 'properties__refusal');
    error.dataset.test = 'document-layers.error';
    error.setAttribute('role', 'alert');
    section.body.append(list, error);
    root.append(section);
    const unwatch = ui.store.watch(
        layerFacts,
        (facts) => {
            // A document with no layers has nothing to show here.
            root.hidden = !facts?.layers.length;
            list.replaceChildren(
                ...(facts?.layers ?? []).map((layer) =>
                    layerRow(ui, layer, facts!.document, error),
                ),
            );
        },
        sameLayers,
    );
    return { root, destroy: unwatch };
}
