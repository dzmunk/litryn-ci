import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadPreferences, savePreferences } from './preferences';

const memory = () => {
    const items = new Map<string, string>();
    return {
        getItem: (key: string) => items.get(key) ?? null,
        setItem: (key: string, value: string) => void items.set(key, value),
    };
};

test('the workspace, the rulers and wrapped Source of each, theme, declaration format, left tab and the sections left open or closed survive a reload', () => {
    const storage = memory();
    const kept = {
        workspace: 'review',
        lastWorkspace: 'write',
        theme: 'dark',
        declarations: 'compact',
        rulers: { write: true, design: false, review: true },
        wrapSource: { write: true, design: false, review: true },
        steadyCaret: true,
        animateCaret: false,
        leftTab: 'outline',
        toggled: ['Page:Composition'],
    } as const;
    savePreferences(storage, kept);
    assert.deepEqual(loadPreferences(storage), kept);
});

test('an unknown or unreadable choice is left at its default', () => {
    const storage = memory();
    storage.setItem(
        'litryn-workspace',
        '{"workspace":"writing","theme":"sepia","leftTab":"styles","rulers":{"write":true,"design":1}}',
    );
    assert.deepEqual(loadPreferences(storage), {});
    storage.setItem('litryn-workspace', 'not json');
    assert.deepEqual(loadPreferences(storage), {});
    assert.deepEqual(loadPreferences(null), {});
});

test('the sections left open or closed are kept as a bounded list of short keys', () => {
    const storage = memory();
    const many = Array.from({ length: 70 }, (_, i) => `Page:Section ${i}`);
    storage.setItem('litryn-workspace', JSON.stringify({ toggled: [...many, 7, 'x'.repeat(97)] }));
    assert.deepEqual(loadPreferences(storage).toggled, many.slice(-64));
    storage.setItem('litryn-workspace', '{"toggled":"Page:Document"}');
    assert.deepEqual(loadPreferences(storage), {});
});

test('storage that refuses a write keeps the tab working', () => {
    const refusing = {
        setItem: () => {
            throw Error('quota');
        },
    };
    savePreferences(refusing, {
        workspace: 'design',
        lastWorkspace: 'design',
        theme: 'system',
        declarations: 'readable',
        rulers: { write: false, design: true, review: false },
        wrapSource: { write: true, design: true, review: true },
        steadyCaret: false,
        animateCaret: true,
        leftTab: 'pages',
        toggled: [],
    });
});
