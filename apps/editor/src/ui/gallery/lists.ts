// The gallery's lists: rows to select and open, and the empty, loading and refused states.
import * as kit from '../kit';
import { type Say, group } from './frame';

export function listsGroup(say: Say) {
    // Lists.
    const pages = kit.list({
        label: 'Pages',
        test: 'kit.list',
        rowTest: 'kit.row',
        onSelect: (k) => say(`list: ${k}`),
        onOpen: (k) => say(`list open: ${k}`),
    });
    pages.setRows(
        ['1', '2', '3', '4'].map((n) => ({
            key: n,
            label: `Page ${n}`,
            detail: n === '1' ? 'i' : n,
        })),
    );
    const emptyList = kit.list({ label: 'Swatches', test: 'kit.list-empty' });
    emptyList.setEmpty('No swatches');
    const loadingList = kit.list({ label: 'Fonts', test: 'kit.list-loading' });
    loadingList.setLoading(true);
    loadingList.setEmpty('Reading fonts');
    const errorList = kit.list({ label: 'Images', test: 'kit.list-error' });
    errorList.setError('An image could not be read');
    for (const box of [pages, emptyList, loadingList, errorList])
        box.classList.add('gallery__box', 'gallery__box--list');
    return group('Lists', pages, emptyList, loadingList, errorList);
}
