import assert from 'node:assert/strict';
import { emptySchema, parseCommandSchema } from '../apps/editor/src/edits/command_schema.ts';
import { completeAt, retainedSelection } from '../apps/editor/src/edits/completion.ts';

// The same canonical shape the native query publishes; see tests/editor_protocol.mjs.
const schema = parseCommandSchema(
    JSON.stringify({
        commands: [
            {
                name: 'note',
                takes: 'inline',
                returns: 'inline',
                inputs: [
                    {
                        name: 'kind',
                        type: 'symbol',
                        required: false,
                        default: 'info',
                        choices: ['info', 'warn'],
                    },
                    { name: 'level', type: 'integer', required: false, default: '1' },
                    { name: 'urgent', type: 'boolean', required: false, default: 'false' },
                ],
            },
            { name: 'plain', takes: 'none', returns: 'inline', inputs: [] },
        ],
    }),
);

// `|` marks the caret; returns the completion and the text after accepting `pick`.
const at = (marked, pick) => {
    const pos = marked.indexOf('|');
    const text = marked.slice(0, pos) + marked.slice(pos + 1);
    const result = completeAt(text, pos, schema);
    if (!result || pick === undefined) return result;
    const option = result.options.find((o) => o.label === pick);
    return text.slice(0, result.from) + option.insert + text.slice(result.to);
};
const labels = (marked) => at(marked)?.options.map((o) => o.label);

assert.deepEqual(labels('Text \\|'), ['note', 'plain']);
assert.deepEqual(labels('Text \\no|'), ['note']);
assert.equal(at('Text \\no|', 'note'), 'Text \\note');
assert.equal(labels('Text \\\\|'), undefined, 'an escaped backslash is prose');
assert.equal(labels('Text \\zz|'), undefined);
assert.equal(labels('Plain prose|'), undefined);
assert.equal(completeAt('\\', 1, emptySchema), null, 'no declarations offer nothing');
assert.match(at('\\p|').options[0].label, /plain/);
assert.equal(at('\\no|').options[0].detail, '(3 inputs){body}');
console.log('PASS command names complete from declarations only');

assert.deepEqual(labels('\\note(|'), ['kind', 'level', 'urgent']);
assert.deepEqual(labels('\\note(ki|'), ['kind']);
assert.equal(at('\\note(ki|', 'kind'), '\\note(kind: ');
assert.deepEqual(labels('\\note(kind: info, |'), ['level', 'urgent'], 'used options leave');
assert.deepEqual(labels('\\note(\n  ki|'), ['kind'], 'option lists wrap');
assert.equal(labels('\\plain(|'), undefined);
assert.equal(labels('\\unknown(|'), undefined);
assert.equal(at('\\note(l|').options[0].detail, 'integer · default 1');
console.log('PASS option names complete inside the adjacent option list');

assert.deepEqual(labels('\\note(kind: |'), ['info', 'warn']);
assert.deepEqual(labels('\\note(kind: w|'), ['warn']);
assert.equal(at('\\note(kind: w|', 'warn'), '\\note(kind: warn', 'a Symbol has no quotes');
assert.equal(at('\\note(kind: "w|")', 'warn'), '\\note(kind: warn)', 'typed quotes are replaced');
assert.deepEqual(labels('\\note(urgent: |'), ['true', 'false']);
assert.deepEqual(labels('\\note(urgent: f|'), ['false']);
assert.equal(labels('\\note(level: |'), undefined, 'a number has no finite list');
console.log('PASS enum and Boolean values complete with exact source spelling');

// The caret outside the options, inside Content or a record offers no option list.
assert.equal(labels('\\note(kind: "a"){bo|'), undefined);
assert.equal(labels('\\note(kind: "a") te|'), undefined);
assert.equal(labels('\\note(a: {te|'), undefined);
assert.equal(labels('\\note(a: (b|'), undefined);
assert.deepEqual(labels('\\note(a: (b: 1), |'), ['kind', 'level', 'urgent']);
assert.deepEqual(labels('\\note(a: {x, y}, |'), ['kind', 'level', 'urgent']);
assert.deepEqual(labels('\\note(a: "x, y:(", |'), ['kind', 'level', 'urgent']);
assert.deepEqual(labels('\\note(a: {\\no|'), ['note'], 'Content commands still complete');
console.log('PASS completion keeps to the option list it can locate');

const options = (...names) => ({
    from: 0,
    to: 0,
    options: names.map((label) => ({ label, detail: '', info: '', insert: label })),
});
assert.equal(retainedSelection(null, options('a', 'b')), 0);
assert.equal(retainedSelection({ ...options('a', 'b'), selected: 1 }, options('x', 'a', 'b')), 2);
assert.equal(retainedSelection({ ...options('a', 'b'), selected: 1 }, options('a')), 0);
console.log('PASS a refreshed list keeps the chosen option while it exists');

assert.throws(() => parseCommandSchema('{}'));
assert.throws(() => parseCommandSchema('not json'));
