// The gallery's controls of the workspace design: scrub number, switch, tabs and
// tree; and the status bar's item and toasts.
import * as kit from '../kit';
import { type Say, group } from './frame';

function treeControl(say: Say) {
    const layers = kit.tree({
        label: 'Layers',
        test: 'kit.tree',
        rowTest: 'kit.tree-row',
        onSelect: (k) => say(`tree: ${k}`),
        onOpen: (k) => say(`tree open: ${k}`),
        onMove: (k, target, position) => say(`tree move: ${k} ${position} ${target}`),
    });
    layers.classList.add('gallery__box');
    layers.setNodes([
        {
            key: 'page',
            label: 'Page 1',
            icon: 'file',
            children: [
                { key: 'title', label: 'Title', icon: 'type' },
                {
                    key: 'group',
                    label: 'Group',
                    icon: 'folder',
                    children: [{ key: 'photo', label: 'Photo', icon: 'image' }],
                },
            ],
        },
        { key: 'master', label: 'Parent page A', icon: 'file' },
    ]);
    return layers;
}

function tabsControl(say: Say) {
    const t = kit.tabs({
        label: 'Review',
        test: 'kit.tabs',
        tabs: [
            { value: 'problems', label: 'Problems', count: 3, test: 'kit.tab-problems' },
            { value: 'history', label: 'History', test: 'kit.tab-history' },
        ],
        onChange: (v) => say(`tabs: ${v}`),
    });
    t.classList.add('gallery__box');
    t.panel('problems').textContent = 'Three problems';
    t.panel('history').textContent = 'No steps yet';
    return t;
}

export function newControlsGroup(say: Say) {
    const scrub = kit.scrubNumber({
        label: 'Tracking',
        value: '0',
        units: [],
        test: 'kit.scrub',
        onCommit: (v) => say(`scrub: ${v}`),
    });
    return group(
        'Workspace controls',
        scrub.element,
        kit.switchControl({
            label: 'Snap to guides',
            checked: true,
            test: 'kit.switch',
            onChange: (on) => say(`switch: ${on}`),
        }),
        kit.switchControl({
            label: 'Hyphenate',
            checked: 'mixed',
            test: 'kit.switch-mixed',
            onChange: (on) => say(`switch-mixed: ${on}`),
        }),
        tabsControl(say),
        treeControl(say),
    );
}

export function statusGroup(say: Say, toasts: kit.KitToaster) {
    const show = kit.button({
        label: 'Save a copy',
        test: 'kit.toast-show',
        onClick: () =>
            toasts.show({
                text: 'Saved a copy as Lower Reach 2.litryn',
                test: 'kit.toast',
                action: { label: 'Open', test: 'kit.toast-action', run: () => say('toast: open') },
            }),
    });
    return group(
        'Status bar and toasts',
        kit.statusItem({ label: 'Page', text: 'Page 3 of 12', test: 'kit.status' }),
        kit.statusItem({
            label: 'Problems',
            text: '2',
            icon: 'triangle-alert',
            detail: 'Two frames are overset',
            test: 'kit.status-problems',
            detailTest: 'kit.status-detail',
            onClick: () => say('status: problems'),
        }),
        show,
    );
}
