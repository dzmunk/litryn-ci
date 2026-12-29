import { test } from 'node:test';
import assert from 'node:assert/strict';
import { problemObject, problemSource } from './problem_object';

/** What the command the source begins with is called. */
const called = (source: string) => problemObject(source, 0).object;

test('an object is called by its kind and its own name, wherever that is written', () => {
    assert.equal(called('\\paginate(report, format: letter){Text}'), 'Text flow report');
    assert.equal(called('\\frame(x: 1in, y: 2in, id: photo){}'), 'Text frame photo');
    assert.equal(called('\\page(cover){}'), 'Page cover');
    assert.equal(called('\\rectangle(x: 1in)'), 'Rectangle');
    assert.equal(called('\\style(body, leading: 12)'), 'Style body');
    assert.equal(
        called('\\style(for: \\heading(level: 2), leading: 12)'),
        'Style for \\heading(level: 2)',
    );
    assert.equal(called('\\let(rust: #a33)'), 'Shared value rust');
    assert.equal(called('\\ref(map, show: title)'), 'Reference map');
});

test('a file is called by the last part of its path', () => {
    assert.equal(called('\\image("pictures/river.png", width: 2in)'), 'Image river.png');
    assert.equal(called('\\include("chapters/one.litryn")'), 'Included file one.litryn');
    assert.equal(called('\\use(house, file: "styles/house.litryn")'), 'Library house');
    assert.equal(called('\\font("House Serif", file: "fonts/x.ttf")'), 'Font House Serif');
});

test('an element of text with no name is told by the words it begins with', () => {
    assert.equal(called('\\heading{The \\emph{lower} reach} after'), 'Heading “The lower reach”');
    assert.equal(called('\\heading(level: 2){}'), 'Heading');
    assert.equal(
        called('\\item{A long item that goes on well past what a list of problems shows}'),
        'Item “A long item that goes on well p…”',
    );
    assert.equal(called('\\heading(method){Method}'), 'Heading method');
    assert.equal(called('\\paginate{Words}'), 'Text flow', 'a text flow is not its first words');
});

test('what makes no object the panels name is called as it is written', () => {
    assert.equal(called('\\hilight{words}'), '\\hilight');
    assert.equal(called('\\strong{words}'), '\\strong');
    assert.equal(called('\\constructor{words}'), '\\constructor');
    assert.equal(problemObject('words alone', undefined).object, 'Text');
});

test('a command that is not closed is called by what it says so far', () => {
    assert.equal(called('\\frame(photo, width: 2in'), 'Text frame photo');
    assert.equal(called('\\heading{The lower reach'), 'Heading “The lower reach”');
    assert.equal(called('\\frame(pho'), 'Text frame');
});

test('the source in error is on one line and short, and left out where the name says it', () => {
    const text = '\\style(body, leading:\n   twelve)';
    const from = text.indexOf('leading'),
        to = text.indexOf(')');
    assert.equal(problemSource(text, { code: 1, from, to, command: 0 }), 'leading: twelve');
    assert.equal(problemSource(text, { code: 1, from: 0, to, command: 0 }), '');
    assert.equal(problemSource(text, { code: 1, from, to: from, command: 0 }), '');
    const long = 'x'.repeat(500);
    assert.equal(problemSource(long, { code: 1, from: 0, to: 500 }).length, 48);
});
