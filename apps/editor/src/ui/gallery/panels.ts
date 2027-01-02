// The gallery's panels: a section of values with their provenance, and the empty, loading and refused states.
import * as kit from '../kit';
import { alignments } from './buttons';
import { type Say, group } from './frame';

export function panelsGroup(say: Say) {
    // A panel of sections, each value with its provenance.
    const panel = kit.panel({ title: 'Properties', test: 'kit.panel' });
    panel.classList.add('gallery__box');
    const character = kit.panelSection({ title: 'Character', overrides: 1, test: 'kit.section' });
    const size = kit.numberField({ label: 'Size', value: '11pt', unit: 'pt', test: 'kit.size' });
    const sizeMark = kit.provenance(size, {
        label: 'Size',
        from: { origin: 'overridden', source: 'paragraph 2' },
        test: 'kit.provenance-overridden',
        resetTest: 'kit.provenance-reset',
        onReset: () => {
            size.value = '10pt';
            sizeMark.set({ origin: 'inherited', source: 'the style body' });
            character.setOverrides(0);
            say('reset: Size');
        },
    });
    const font = kit.textField({ label: 'Font', value: 'Source Serif 4', test: 'kit.font' });
    kit.provenance(font, {
        label: 'Font',
        from: { origin: 'inherited', source: 'the style body', style: 'body' },
        test: 'kit.provenance-inherited',
        onEdit: (style) => say(`edit: ${style}`),
    });
    const tracking = kit.numberField({ label: 'Tracking', value: '0', unit: '‰', units: [] });
    kit.provenance(tracking, {
        label: 'Tracking',
        from: { origin: 'default', source: "the engine's default" },
        test: 'kit.provenance-default',
    });
    character.body.append(size.element, font.element, tracking.element);
    const paragraph = kit.panelSection({
        title: 'Paragraph',
        expanded: false,
        test: 'kit.section-collapsed',
    });
    paragraph.body.append(
        kit.segmented({ label: 'Alignment', choices: alignments, value: 'justify' }),
    );
    panel.body.append(character, paragraph);
    const emptyPanel = kit.panel({ title: 'Layers', test: 'kit.panel-empty' });
    emptyPanel.classList.add('gallery__box');
    emptyPanel.setEmpty('No objects on this page');
    const loadingPanel = kit.panel({ title: 'Images', test: 'kit.panel-loading' });
    loadingPanel.classList.add('gallery__box');
    loadingPanel.setLoading(true);
    loadingPanel.setEmpty('Reading');
    const errorPanel = kit.panel({ title: 'Problems', test: 'kit.panel-error' });
    errorPanel.classList.add('gallery__box');
    errorPanel.setError('The engine stopped');
    return group('Panels', panel, emptyPanel, loadingPanel, errorPanel);
}
