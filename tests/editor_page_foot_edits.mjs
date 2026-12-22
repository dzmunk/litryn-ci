// A paragraph at a page's foot under its widow rule (PUBLISHING "The paragraph-local edit"): typed
// into, it is taken as its paragraph's, under verify, the full-edit control and the cold route
// alike.
import { compare } from './paragraph_edit_journeys.mjs';

// A paragraph at a page's foot that a typed word makes one line longer moves whole to the next page
// under its widow rule. Typed into again, it is moved there as the last build moved it, with the same
// floor and cut: the composer takes the edit as its paragraph's, not placing every later paragraph.
{
    const report = Array.from(
        { length: 335 },
        (_, i) =>
            `Unrelated paragraph ${i} has enough words in it to wrap across several lines of the ` +
            'page body it is set in, as the ordinary paragraphs of a report or a book chapter do, and ' +
            'then it ends a few words later.',
    );
    const source = Buffer.from(
        `\\paginate(text, margin: 0.75in){${report.join('\n\n')}\n\nLast words here.\n\n}\n`,
    );
    let at = source.lastIndexOf('paragraph 167 has enough');
    const edits = [...'and the '].map((text) => ({ from: at, to: at++, text }));
    const all = 'targets,pages,display,realization,view,semantics,faces,graph';
    // The word that wraps changes the paragraph's lines and brings a page more: the composer still
    // takes it as its paragraph's, placing every later paragraph. The display keeps the prefix
    // before the changed page even as the page count grows.
    await compare(
        'a paragraph its widow rule moved whole',
        source,
        edits,
        ['taken', 'taken', 'taken', 'lines', 'taken', 'taken', 'taken', 'taken'],
        ['taken', 'taken', 'taken', 'taken', 'taken', 'taken', 'taken', 'taken'],
        Array(edits.length).fill(all),
    );
}
console.log('PASS a paragraph its widow rule moved whole is taken as its paragraph again');
