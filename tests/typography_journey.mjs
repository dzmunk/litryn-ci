// The same finite SDK intentions run on independent hosts. Only inputs and
// detached results cross that boundary; no parsed model or layout is shared.
import { storySource } from './story_fixture.mjs';
export async function typographyJourney(engine, source) {
    const check = (condition, message) => {
        if (!condition) throw Error(message);
    };
    const token = (s) => ({ document: s.document, revision: s.revision });
    const next = (s) => ({ ...token(s), sequence: String(BigInt(s.highWater) + 1n) });
    const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
    let s = await engine.snapshot();
    s = await engine.openSource(
        next(s),
        new TextEncoder().encode(source),
        'Paragraph typography.litryn',
    );
    check(!s.trusted, 'Open is untrusted');
    const original = s.source,
        changes = [];
    const mutate = async (command) => {
        const before = s.source;
        s = await engine.mutate(next(s), command);
        check(
            !s.result.status,
            'Native intention refused ' + JSON.stringify({ command, result: s.result }),
        );
        if (s.result.committed)
            changes.push({ command, before: Array.from(before), after: Array.from(s.source) });
    };
    await mutate({
        kind: 'style-create',
        style: 'BookBody',
        // The editor's Book body shortcut, as ordinary values.
        settings: {
            'font-size': { numerator: '11', denominator: '72' },
            language: 'en-us',
            'font-weight': 400,
            italic: false,
            leading: { numerator: '7', denominator: '36' },
            'space-before': { numerator: '0', denominator: '1' },
            'space-after': { numerator: '1', denominator: '12' },
            'break-before': 'none',
            'keep-with-next': 0,
            orphans: 2,
            widows: 2,
        },
        composition: [
            ['align', 1],
            ['hyphenate', 1],
            ['word-spacing.min', '75%'],
            ['word-spacing.max', '150%'],
            ['glyph-scaling.min', '99%'],
            ['glyph-scaling.max', '101%'],
            ['letter-spacing.min', '0%'],
            ['letter-spacing.max', '0%'],
            ['protrusion', 1],
            ['scoring.line-penalty', 10],
            ['scoring.auto-hyphen-penalty', 100],
        ],
    });
    check(!s.trusted, 'Creating a preset cannot grant trust');
    const declared = await engine.typography(token(s), { style: 'BookBody' });
    check(
        declared.settings?.justify === true &&
            declared.settings.scoring[1] === 100 &&
            JSON.stringify([
                declared.settings.wordSpacing,
                declared.settings.glyphScaling,
                declared.settings.letterSpacing,
            ]) ===
                JSON.stringify([
                    { min: '75%', desired: '100%', max: '150%' },
                    { min: '99%', desired: '100%', max: '101%' },
                    { min: '0%', desired: '0%', max: '0%' },
                ]),
        'Explicit preset settings',
    );
    await mutate({ kind: 'trust' });
    const compose = async () => {
        s = await engine.compose(token(s));
        check(s.layout.publication, 'Current publication required');
    };
    const select = async () => {
        const from = s.projection.indexOf('First paragraph') + 2;
        const selected = await engine.selection(token(s), { from, to: from });
        check(selected.target, 'Native caret authority required');
        return selected.target;
    };
    await compose();
    let target = await select();
    await mutate({ kind: 'paragraph-style', style: 'BookBody', target });
    await compose();
    target = await select();
    const inherited = await engine.typography(token(s), { target });
    check(
        inherited.settings?.hyphenation && inherited.settings.scopes[1] === 3,
        'Paragraph style supplies effective hyphenation',
    );
    await mutate({
        kind: 'paragraph-composition',
        target,
        field: 'hyphenate',
        inherit: false,
        value: 0,
    });
    await compose();
    target = await select();
    const local = await engine.typography(token(s), { target });
    check(
        local.settings?.hyphenation === false && local.settings.scopes[1] === 4,
        'Local Off reaches paragraph',
    );
    await mutate({
        kind: 'paragraph-composition',
        target,
        field: 'hyphenate',
        inherit: true,
        value: null,
    });
    await compose();
    target = await select();
    const restored = await engine.typography(token(s), { target });
    check(
        restored.settings?.hyphenation && restored.settings.scopes[1] === 3,
        'Reset restores inheritance',
    );
    // A signed range part, local to the paragraph: it writes only itself, and max stays inherited,
    // the engine's: the preset left out the 0% its document already has.
    await mutate({
        kind: 'paragraph-composition',
        target,
        field: 'letter-spacing.min',
        inherit: false,
        value: '-0.4%',
    });
    await compose();
    target = await select();
    const spaced = await engine.typography(token(s), { target });
    check(
        spaced.settings?.letterSpacing.min === '-0.4%' &&
            spaced.settings.letterSpacing.max === '0%' &&
            spaced.settings.scopes[11] === 4 &&
            spaced.settings.scopes[13] === 0,
        'Local letter spacing minimum reaches paragraph',
    );
    // A local desired value, between the style's min and max: every line of the paragraph is
    // set with it.
    await mutate({
        kind: 'paragraph-composition',
        target,
        field: 'word-spacing.desired',
        inherit: false,
        value: '90%',
    });
    await compose();
    target = await select();
    const desired = await engine.typography(token(s), { target });
    check(
        desired.settings?.wordSpacing.desired === '90%' &&
            desired.settings.wordSpacing.min === '75%' &&
            desired.settings.scopes[4] === 4 &&
            desired.settings.scopes[3] === 3,
        'Local desired word spacing reaches paragraph',
    );
    const final = s.source;
    for (let i = 0; i < 6; i++) await mutate({ kind: 'undo' });
    check(same(s.source, original), 'Exact transaction Undo');
    for (let i = 0; i < 6; i++) await mutate({ kind: 'redo' });
    check(same(s.source, final), 'Exact transaction Redo');
    await compose();
    const publication = s.layout.publication.publication;
    const preflight = await engine.preflight(token(s), publication);
    check(preflight.report?.blocked === 0, 'Preflight must pass');
    const facts = await engine.facts(token(s), publication),
        proof = await engine.proof(token(s), publication, { format: 'pdf' });
    check(facts.bytes && proof.bytes, 'Canonical facts and PDF required');
    return {
        source: Array.from(s.source),
        changes,
        settings: restored.settings,
        preflight: preflight.report,
        facts: Array.from(facts.bytes),
        proof: Array.from(proof.bytes),
        exactUndo: true,
        exactRedo: true,
    };
}
export const typographySource = storySource(
    String.raw`\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",align:justify,hyphenate:false)
\document(style:basic)
`,
    `First paragraph has enough ordinary words to demonstrate a declared style and its explicit local override. The same native owner chooses every line.

Second paragraph preserves its document settings.`,
);
