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
    const sizeMark = kit.provenance({
        origin: 'overridden',
        source: 'paragraph 2',
        field: 'Size',
        test: 'kit.provenance-overridden',
        resetTest: 'kit.provenance-reset',
        onReset: () => {
            size.value = '10pt';
            sizeMark.set('inherited', 'style Body');
            character.setOverrides(0);
            say('reset: Size');
        },
    });
    size.row.append(sizeMark);
    const font = kit.textField({ label: 'Font', value: 'Source Serif 4', test: 'kit.font' });
    font.row.append(
        kit.provenance({
            origin: 'inherited',
            source: 'style Body',
            field: 'Font',
            test: 'kit.provenance-inherited',
        }),
    );
    const tracking = kit.numberField({ label: 'Tracking', value: '0', unit: '‰', units: [] });
    tracking.row.append(
        kit.provenance({
            origin: 'default',
            source: "the engine's default",
            field: 'Tracking',
            test: 'kit.provenance-default',
        }),
    );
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
