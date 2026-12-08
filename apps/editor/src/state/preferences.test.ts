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

test('the workspace, theme, declaration format, left tab and collapsed sections survive a reload', () => {
    const storage = memory();
    const kept = {
        workspace: 'review',
        lastWorkspace: 'write',
        theme: 'dark',
        declarations: 'compact',
        steadyCaret: true,
        animateCaret: false,
        leftTab: 'outline',
        collapsed: ['Page:Composition'],
    } as const;
    savePreferences(storage, kept);
    assert.deepEqual(loadPreferences(storage), kept);
});

test('an unknown or unreadable choice is left at its default', () => {
    const storage = memory();
    storage.setItem(
        'litryn-workspace',
        '{"workspace":"writing","theme":"sepia","leftTab":"styles"}',
    );
    assert.deepEqual(loadPreferences(storage), {});
    storage.setItem('litryn-workspace', 'not json');
    assert.deepEqual(loadPreferences(storage), {});
    assert.deepEqual(loadPreferences(null), {});
});

test('collapsed sections are kept as a bounded list of short keys', () => {
    const storage = memory();
    const many = Array.from({ length: 70 }, (_, i) => `Page:Section ${i}`);
    storage.setItem(
        'litryn-workspace',
        JSON.stringify({ collapsed: [...many, 7, 'x'.repeat(97)] }),
    );
    assert.deepEqual(loadPreferences(storage).collapsed, many.slice(-64));
    storage.setItem('litryn-workspace', '{"collapsed":"Page:Document"}');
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
        steadyCaret: false,
        animateCaret: true,
        leftTab: 'pages',
        collapsed: [],
    });
});
