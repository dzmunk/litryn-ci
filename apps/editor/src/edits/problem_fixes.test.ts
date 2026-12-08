import { test } from 'node:test';
import assert from 'node:assert/strict';
import { closeNames } from './close_names';
import {
    EMPTY_BODY,
    MATH_NAME,
    problemFixes,
    problemNote,
    UNKNOWN_COMMAND,
    UNKNOWN_COMMAND_VALUE,
    UNKNOWN_OPTION,
    UNKNOWN_STYLE,
    UNKNOWN_VALUE,
    VALUE_CONTEXT,
    VALUE_KIND,
    valueNote,
    UNNUMBERED_TARGET,
    UNTITLED_TARGET,
} from './problem_fixes';

const apply = (text: string, fix: { change: { from: number; to: number; insert: string } }) =>
    text.slice(0, fix.change.from) + fix.change.insert + text.slice(fix.change.to);
const commands = ['strong', 'emph', 'strike', 'underline', 'heading', 'ref', 'link'];
const names = commands.map((name) => ({ name, options: [] as string[] }));

test('a call to no command is removed keeping its text, or takes a close current name', () => {
    const text = 'See the \\strogn(x: 1){narrows} here.';
    const from = text.indexOf('\\'),
        to = text.indexOf(' here');
    const fixes = problemFixes(text, { code: UNKNOWN_COMMAND, from, to }, names);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Remove the command and keep its text', 'Use \\strong'],
    );
    assert.equal(apply(text, fixes[0]!), 'See the narrows here.');
    assert.equal(fixes[0]!.caret, text.indexOf('\\') + 'narrows'.length);
    assert.equal(apply(text, fixes[1]!), 'See the \\strong(x: 1){narrows} here.');
});

test('a body with nested braces and escapes is kept exactly', () => {
    const text = 'a \\nosuch{b \\emph{c} \\} d} e';
    const [keep] = problemFixes(text, { code: UNKNOWN_COMMAND, from: 2, to: 25 }, names);
    assert.equal(apply(text, keep!), 'a b \\emph{c} \\} d e');
});

test('a call with no body is removed whole, and an unclosed one offers nothing', () => {
    const text = 'x \\nosuch y';
    const [remove] = problemFixes(text, { code: UNKNOWN_COMMAND, from: 2, to: 9 }, names);
    assert.equal(remove!.label, 'Remove the command');
    assert.equal(apply(text, remove!), 'x  y');
    assert.deepEqual(
        problemFixes('x \\nosuch{y', { code: UNKNOWN_COMMAND, from: 2, to: 11 }, names),
        [],
    );
});

test('close names come only from the vocabulary, nearest first, at most three', () => {
    assert.deepEqual(closeNames('emhp', commands), ['emph']); // two neighbours swapped: one edit
    assert.deepEqual(closeNames('mhpe', commands), []);
    assert.deepEqual(closeNames('emp', commands), ['emph']);
    assert.deepEqual(closeNames('heding', commands), ['heading']);
    assert.deepEqual(closeNames('zzzzzz', commands), []);
});

test('close names are found however long the names', () => {
    const long = 'section-'.repeat(40);
    const names = [long + 'intro', long + 'Intro', long + 'outro', long + 'intro-extra'];
    // One swap away; the one equal in case comes before the one that differs only in case.
    assert.deepEqual(closeNames(long + 'itnro', names), [long + 'intro', long + 'Intro']);
    assert.deepEqual(closeNames(long + 'intro', names), []);
    // Case aside it is one edit; in case, 300 more: still found, after the nearer one.
    const upper = long.toUpperCase() + 'INTRO';
    assert.deepEqual(closeNames(long + 'intrx', [upper, long + 'intro']), [long + 'intro', upper]);
});

test('close names tie as litryn compile breaks them: letter case, then byte order', () => {
    assert.deepEqual(closeNames('Strong', ['strong', 'Strung']), ['strong', 'Strung']);
    assert.deepEqual(closeNames('Strng', ['strong', 'Strong']), ['Strong', 'strong']);
    assert.deepEqual(closeNames('cat', ['bat', 'cab', 'car']), ['bat', 'cab', 'car']);
    // A name in scope is no problem's and has no close one.
    assert.deepEqual(closeNames('emph', commands), []);
});

test('a call to no command takes a close built-in command though the document declares none', () => {
    const text = 'a \\strng{b} c';
    const fixes = problemFixes(text, { code: UNKNOWN_COMMAND, from: 2, to: 11 }, []);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Remove the command and keep its text', 'Use \\strong'],
    );
    const value = '\\style(body, color: \\tnit(black, 50%))';
    const at = value.indexOf('\\tnit');
    assert.deepEqual(
        problemFixes(value, { code: UNKNOWN_COMMAND_VALUE, from: at, to: at + 4 }, []).map(
            (f) => f.label,
        ),
        ['Use \\tint'],
    );
});

test('an option its command does not take is removed, or renamed to a close option of it', () => {
    const text = '\\format(font-wieght: 700){Heavy.}';
    const at = text.indexOf('font-wieght');
    const fixes = problemFixes(text, { code: UNKNOWN_OPTION, from: at, to: at + 16 }, []);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Remove the option', 'Use font-weight'],
    );
    assert.equal(apply(text, fixes[1]!), '\\format(font-weight: 700){Heavy.}');
});

test('every option the value matrix gives a command is a close name, its x, y, width and height too', () => {
    const cases = [
        ['\\style(body, font-sise: 12pt)', 'font-sise', 'font-size'],
        ['\\paginate{\\heading(font-sise: 20pt){x}}', 'font-sise', 'font-size'],
        [
            '\\page(p, width: 8in, height: 9in){\\rectangle(width: 1in, hieght: 1in)}',
            'hieght',
            'height',
        ],
        ['\\page(p, width: 8in, height: 9in){\\group(x: 1in, yy: 1in){}}', 'yy', 'y'],
        [
            '\\page(p, width: 8in, height: 9in){\\ellipse(width: 1in, heigth: 1in)}',
            'heigth',
            'height',
        ],
        ['\\paginate{\\image("f.png", sha265: "0")}', 'sha265', 'sha256'],
    ];
    for (const [text, wrong, right] of cases) {
        const at = text.indexOf(wrong);
        const fixes = problemFixes(
            text,
            { code: UNKNOWN_OPTION, from: at, to: at + wrong.length },
            [],
        );
        assert.deepEqual(
            fixes.map((f) => f.label),
            ['Remove the option', `Use ${right}`],
            text,
        );
    }
});

test('a style, a shared value or a paint naming nothing is renamed to a declared one', () => {
    const text =
        '\\let(gap: 4pt, accent: (r: 200, g: 0, b: 0))\n\\style(body, font-size: 11pt)\n' +
        '\\paginate(margin: gapp){\\block(bdy){x} \\format(color: acent){y} \\format(color: blak){z}}';
    const style = text.indexOf('bdy');
    const [toBody] = problemFixes(text, { code: UNKNOWN_STYLE, from: style, to: style + 3 }, []);
    assert.equal(toBody!.label, 'Use body');
    const value = text.indexOf('gapp');
    const [toGap] = problemFixes(text, { code: UNKNOWN_VALUE, from: value, to: value + 4 }, []);
    assert.equal(apply(text, toGap!).includes('margin: gap)'), true);
    const paint = text.indexOf('acent');
    assert.deepEqual(
        problemFixes(text, { code: VALUE_KIND, from: paint, to: paint + 5 }, []).map(
            (f) => f.label,
        ),
        ['Use accent'],
    );
    const black = text.indexOf('blak');
    assert.deepEqual(
        problemFixes(text, { code: VALUE_KIND, from: black, to: black + 4 }, []).map(
            (f) => f.label,
        ),
        ['Use black'],
    );
    // A call in a value to no command takes a close command's name.
    const tint = '\\style(body, color: \\tnit(black, 50%))';
    const call = tint.indexOf('\\tnit');
    const [toTint] = problemFixes(tint, { code: VALUE_KIND, from: call, to: call + 17 }, []);
    assert.equal(toTint!.label, 'Use \\tint');
    assert.equal(apply(tint, toTint!), '\\style(body, color: \\tint(black, 50%))');
    // Another option's value of another kind is no paint's name.
    const align = '\\block(align: blak){x}';
    assert.deepEqual(problemFixes(align, { code: VALUE_KIND, from: 14, to: 18 }, []), []);
});

test('a name maths has not is renamed to a close maths name, never to a command', () => {
    const text = 'area \\( \\pi r^2 + \\sqr{x} \\)';
    const at = text.indexOf('\\sqr');
    const fixes = problemFixes(text, { code: MATH_NAME, from: at, to: at + 4 }, names);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Use \\sqrt'],
    );
    assert.equal(apply(text, fixes[0]!), 'area \\( \\pi r^2 + \\sqrt{x} \\)');
    const swapped = '\\(\\alpah\\)';
    assert.equal(
        problemFixes(swapped, { code: MATH_NAME, from: 2, to: 8 }, names)[0]!.label,
        'Use \\alpha',
    );
    const far = '\\( \\qqqqqqq \\)';
    assert.deepEqual(problemFixes(far, { code: MATH_NAME, from: 3, to: 11 }, names), []);
});

test('an unknown option is removed with its separator, and the parentheses with the only one', () => {
    const middle = '\\strong(a: 1, bogus: "x, y", b: 2){t}';
    const at = middle.indexOf('bogus');
    const [fix] = problemFixes(middle, { code: UNKNOWN_OPTION, from: at, to: at + 5 }, names);
    assert.equal(apply(middle, fix!), '\\strong(a: 1, b: 2){t}');
    const last = '\\strong(a: 1, bogus: (x: 1)){t}';
    const [end] = problemFixes(
        last,
        { code: UNKNOWN_OPTION, from: last.indexOf('bogus'), to: last.indexOf('bogus') + 5 },
        names,
    );
    assert.equal(apply(last, end!), '\\strong(a: 1){t}');
    const only = '\\strong(bogus: 1){t}';
    const [alone] = problemFixes(only, { code: UNKNOWN_OPTION, from: 8, to: 13 }, names);
    assert.equal(apply(only, alone!), '\\strong{t}');
});

test('other problems offer no fix', () => {
    assert.deepEqual(problemFixes('x', { code: 1, from: 0, to: 1 }, names), []);
});

test('a reference to an unnumbered target numbers it, numbers its kind, or shows its title', () => {
    const plain = 'See \\ref(methods).';
    const [add] = problemFixes(plain, { code: UNNUMBERED_TARGET, from: 4, to: 18 }, names);
    assert.equal(add!.label, 'Show its title instead');
    assert.equal(apply(plain, add!), 'See \\ref(methods, show: title).');
    const shown = 'See \\ref(methods, show: number).';
    const [swap] = problemFixes(shown, { code: UNNUMBERED_TARGET, from: 4, to: 32 }, names);
    assert.equal(apply(shown, swap!), 'See \\ref(methods, show: title).');
    // A heading written in the text: number it, or every heading of its level through a new
    // `for:` style, the caret kept at the reference.
    const heading = '\\heading(methods, level: 2){Methods}\n\nSee \\ref(methods).';
    const from = heading.indexOf('\\ref');
    const fixes = problemFixes(heading, { code: UNNUMBERED_TARGET, from, to: from + 14 }, names);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Number this one', 'Number all level 2 headings', 'Show its title instead'],
    );
    assert.equal(
        apply(heading, fixes[0]!),
        '\\heading(methods, level: 2, numbering: arabic){Methods}\n\nSee \\ref(methods).',
    );
    assert.equal(fixes[0]!.caret, from + ', numbering: arabic'.length);
    assert.equal(
        apply(heading, fixes[1]!),
        '\\style(for: \\heading(level: 2), numbering: arabic)\n' + heading,
    );
    // An equation has no title; its kind's style setting numbering: none takes arabic instead.
    const equation =
        '\\style(for: \\equation, numbering: none)\n\\equation(mean, numbering: none){x}\nSee \\ref(to: mean).';
    const at = equation.indexOf('\\ref');
    const own = problemFixes(equation, { code: UNNUMBERED_TARGET, from: at, to: at + 15 }, names);
    assert.deepEqual(
        own.map((f) => f.label),
        ['Number this one', 'Number all equations'],
    );
    assert.equal(
        apply(equation, own[0]!),
        equation.replace('(mean, numbering: none)', '(mean, numbering: arabic)'),
    );
    assert.equal(
        apply(equation, own[1]!),
        equation.replace('\\equation, numbering: none', '\\equation, numbering: arabic'),
    );
});

test('a reference asking for the title of a target with none shows its page instead', () => {
    const text = 'See \\ref(mean, show: title).';
    const [page] = problemFixes(text, { code: UNTITLED_TARGET, from: 4, to: 27 }, names);
    assert.equal(page!.label, 'Show its page instead');
    assert.equal(apply(text, page!), 'See \\ref(mean, show: page).');
});

test('an option a declared command does not take is renamed to one of its inputs', () => {
    const shout = [{ name: 'shout', options: ['level', 'tone'] }];
    const text = '\\shout(levle: 2){x}';
    const at = text.indexOf('levle');
    const fixes = problemFixes(text, { code: UNKNOWN_OPTION, from: at, to: at + 8 }, shout);
    assert.deepEqual(
        fixes.map((f) => f.label),
        ['Remove the option', 'Use level'],
    );
    assert.equal(problemNote(text, { code: UNKNOWN_OPTION, from: at, to: at + 8 }, shout), '');
});

test('an option no close one renames says which commands take it', () => {
    const shout = [{ name: 'shout', options: ['tone'] }];
    const note = (text: string, name: string) => {
        const at = text.indexOf(name);
        return problemNote(text, { code: UNKNOWN_OPTION, from: at, to: at + name.length }, shout);
    };
    assert.equal(
        note('\\paginate(font-weight: 700){x}', 'font-weight'),
        '`font-weight` is an option of `\\block`, `\\caption`, `\\cell` and others',
    );
    assert.equal(note('\\frame(tone: 2)', 'tone'), '`tone` is an option of `\\shout`');
    assert.equal(note('\\frame(zzzzz: 2)', 'zzzzz'), '');
});

test('a value its option refuses says what the option takes, by the context its command reads', () => {
    const note = (text: string, value: string, code = VALUE_KIND) => {
        const at = text.indexOf(value);
        return problemNote(text, { code, from: at, to: at + value.length }, []);
    };
    assert.equal(
        note('\\style(s, space-before: -1pt)', '-1pt'),
        "`space-before` takes a nonnegative Length, absolute or in em of the paragraph's own font size, inherited as written (LANGUAGE §6)",
    );
    assert.equal(
        note('\\paginate(body, width: 50%){x}', '50%', VALUE_CONTEXT),
        '`width` takes a positive absolute Length',
    );
    assert.match(
        note('\\style(s, word-spacing: (min: 200%))', '200%'),
        /^`min` in `word-spacing` takes a Ratio/,
    );
    assert.match(note('\\frame(f, stroke: (width: -1pt))', '-1pt'), /^`stroke` takes /);
    assert.equal(note('\\let(gap: -1pt)', '-1pt'), '');
    assert.equal(note('\\shout(tone: 2)', '2'), '');
    assert.equal(
        valueNote('\\page(p, width: -1in)', { code: VALUE_KIND, from: 16, to: 20 }),
        note('\\page(p, width: -1in)', '-1in'),
    );
});

test('an inline format with nothing in its braces offers Remove, which takes its bytes away', () => {
    const text = 'A \\color((r: 200, g: 0, b: 0)){} B \\emph{} C';
    for (const call of ['\\color((r: 200, g: 0, b: 0)){}', '\\emph{}']) {
        const from = text.indexOf(call);
        const fixes = problemFixes(text, { code: EMPTY_BODY, from, to: from + call.length }, names);
        assert.deepEqual(
            fixes.map((f) => [f.kind, f.label]),
            [['remove', 'Remove']],
        );
        assert.equal(apply(text, fixes[0]!).includes(call), false);
        assert.equal(fixes[0]!.caret, from);
    }
});
