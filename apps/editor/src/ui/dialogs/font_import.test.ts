import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
    addedText,
    collectionFace,
    collectionFaces,
    fontFactsText,
    fontKind,
    fontPath,
    localFamilies,
} from './font_import';

const bytes = (tag: string) => new Uint8Array([...tag].map((c) => c.charCodeAt(0)));

test('a face file is TrueType or CFF, or a collection of faces', () => {
    assert.equal(fontKind(bytes('\0\x01\0\0head')), 'ttf');
    assert.equal(fontKind(bytes('true')), 'ttf');
    assert.equal(fontKind(bytes('OTTO')), 'otf');
    assert.equal(fontKind(bytes('ttcf')), 'ttc');
    assert.equal(fontKind(bytes('wOF2')), null);
    assert.equal(fontKind(new Uint8Array()), null);
});

test("a collection's faces, and the one with a PostScript name", () => {
    // Two faces, each a directory of one name table holding name ID 6 in UTF-16BE.
    const out: number[] = [];
    const u16 = (v: number) => out.push(v >> 8, v & 255);
    const u32 = (v: number) => (u16(v >>> 16), u16(v & 0xffff));
    const names = ['House-Regular', 'House-Bold'];
    const face = (name: string) => 12 + 16 + 6 + 12 + 2 * name.length;
    const at = [20, 20 + face(names[0])];
    [...'ttcf'].forEach((c) => out.push(c.charCodeAt(0)));
    u32(0x10000);
    u32(2);
    at.forEach(u32);
    names.forEach((name, i) => {
        u32(0x10000);
        u16(1);
        (u16(0), u16(0), u16(0));
        [...'name'].forEach((c) => out.push(c.charCodeAt(0)));
        u32(0);
        u32(at[i] + 28);
        u32(18 + 2 * name.length);
        (u16(0), u16(1), u16(18));
        (u16(3), u16(1), u16(0x409), u16(6), u16(2 * name.length), u16(0));
        [...name].forEach((c) => u16(c.charCodeAt(0)));
    });
    const collection = new Uint8Array(out);
    assert.equal(collectionFaces(collection), 2);
    assert.equal(collectionFace(collection, 'House-Bold'), 1);
    assert.equal(collectionFace(collection, 'House-Regular'), 0);
    assert.equal(collectionFace(collection, 'House-Italic'), -1);
    assert.equal(fontPath('House', 'ttc'), 'fonts/House.ttc');
});

test("a face's project path is one segment under fonts/ with its kind's extension", () => {
    assert.equal(fontPath('Tinos-Regular.ttf', 'ttf'), 'fonts/Tinos-Regular.ttf');
    assert.equal(fontPath('Source Serif 4 Bold', 'otf'), 'fonts/Source-Serif-4-Bold.otf');
    assert.equal(fontPath('../Ünï.TTF', 'ttf'), 'fonts/n-.ttf');
    assert.equal(fontPath('...', 'otf'), 'fonts/font.otf');
});

test('local faces group by family, the families in name order', () => {
    const face = (family: string, postscriptName: string) => ({
        family,
        postscriptName,
        blob: async () => new Blob(),
    });
    const families = localFamilies([
        face('Tinos', 'Tinos-Bold'),
        face('Arimo', 'Arimo-Regular'),
        face('Tinos', 'Tinos-Regular'),
    ]);
    assert.deepEqual([...families.keys()], ['Arimo', 'Tinos']);
    assert.deepEqual(
        families.get('Tinos')!.map((f) => f.postscriptName),
        ['Tinos-Bold', 'Tinos-Regular'],
    );
});

test("what adding says, and each file's licence in Dependencies", () => {
    assert.equal(
        addedText([{ path: 'fonts/a.ttf', embedding: 'installable', family: 'A' }]),
        'Declared one face of A.',
    );
    assert.equal(
        addedText([
            { path: 'fonts/a.ttf', embedding: 'restricted', family: 'A' },
            { path: 'fonts/b.ttf', embedding: 'preview', family: 'A' },
        ]),
        "Declared 2 faces of A. fonts/a.ttf's licence does not allow embedding: PDF and SVG " +
            'export refuse text set in it. fonts/b.ttf is licensed for preview and print: a ' +
            'project carrying it warns (4065).',
    );
    assert.equal(fontFactsText({ embedding: 'editable' }), '');
    assert.equal(
        fontFactsText({ embedding: 'preview', instances: [] }),
        ' · Licensed for preview and print: a project carrying it warns · Not drawn in this publication',
    );
    assert.equal(
        fontFactsText({
            embedding: 'installable',
            instances: [
                [700, 1000],
                [300, 875],
            ],
        }),
        ' · In use: weight 300 at 87.5%, weight 700',
    );
});
