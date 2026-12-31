// The component kit's gallery: every kit control in its states, in the System, Light and Dark
// themes. A development page (the app's address with #kit), not an example document: it opens
// no session and writes nothing. tests/editor_kit_browser.mjs drives it through its test hooks.
import * as kit from '../kit';
import { buttonsGroup } from './buttons';
import { checksGroup } from './checks';
import { fieldsGroup } from './fields';
import { formattingGroup } from './formatting';
import type { Say } from './frame';
import { listsGroup } from './lists';
import { newControlsGroup, statusGroup } from './new_controls';
import { noticesGroup } from './notices';
import { dialogGroup, menusGroup } from './overlays';
import { panelsGroup } from './panels';

function themeControl(say: Say) {
    // System follows the system's preference; Light and Dark choose one (ui/styles/tokens.css).
    return kit.segmented({
        label: 'Theme',
        choices: [
            { value: 'system', label: 'System' },
            { value: 'light', label: 'Light' },
            { value: 'dark', label: 'Dark' },
        ],
        value: document.documentElement.dataset.theme ?? 'system',
        test: 'kit.theme',
        onChange: (v) => {
            if (v === 'system') delete document.documentElement.dataset.theme;
            else document.documentElement.dataset.theme = v;
            say(`theme: ${v}`);
        },
    });
}

export function showKitGallery() {
    document.title = 'Litryn Component Gallery';
    const log = document.createElement('p');
    log.className = 'gallery__log';
    log.dataset.test = 'kit.log';
    log.setAttribute('role', 'status');
    const say: Say = (text) => {
        log.textContent = text;
    };
    const head = document.createElement('header');
    head.className = 'gallery__head';
    const title = document.createElement('h1');
    title.textContent = 'Component Gallery';
    head.append(title, themeControl(say), log);
    const toasts = kit.toaster({ test: 'kit.toasts' });
    const main = document.createElement('main');
    main.className = 'gallery';
    main.dataset.test = 'kit.gallery';
    main.append(
        head,
        buttonsGroup(say),
        fieldsGroup(say),
        checksGroup(say),
        panelsGroup(say),
        dialogGroup(say),
        menusGroup(say),
        listsGroup(say),
        noticesGroup(say),
        newControlsGroup(say),
        formattingGroup(say),
        statusGroup(say, toasts),
        toasts.root,
    );
    // The gallery takes the page's place; the stylesheet, at the page's end, stays.
    for (const child of [...document.body.children]) if (child.localName !== 'link') child.remove();
    document.body.prepend(main);
    kit.showTooltips(document);
}
