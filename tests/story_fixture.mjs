// Text belongs to a \paginate, which generates its pages. Fixtures write it, so each test
// keeps writing only the head and the body it cares about.
export const storySource = (head, body, { id = 'text', pages = '' } = {}) =>
    `${head}\\paginate(${id}${pages && ',' + pages}){\n${body}\n}\n`;
// Where text typed at the end of the last story's body lands: its last byte before the blank
// lines and the closing brace on a line of its own.
const storyEnd = (source) => {
    let end = source.lastIndexOf('\n}');
    while (source[end - 1] === '\n') end--;
    return end;
};
export const atStoryEnd = (source, text) => {
    const end = storyEnd(source);
    return source.slice(0, end) + text + source.slice(end);
};
// Just after the opening brace of story or paginate `id`, or -1.
const opened = (source, id) => {
    const story = source.search(new RegExp(`\\\\story\\(${id}[,)]`));
    if (story >= 0) return source.indexOf('){', story) + 2;
    const paginate = source.search(new RegExp(`\\\\paginate\\(${id}[,)]`));
    return paginate < 0 ? -1 : source.indexOf('{', source.indexOf(')', paginate)) + 1;
};
// The byte offset of the nth paragraph of a story.
export const paragraphStart = (source, paragraph, id = 'text') => {
    let at = opened(source, id);
    while (source[at] === '\n') at++;
    for (let i = 0; i < paragraph; i++) at = source.indexOf('\n\n', at) + 2;
    return at;
};
// The source with text typed at the start of the nth paragraph of a story.
export const atParagraphStart = (source, paragraph, text, id = 'text') => {
    const at = paragraphStart(source, paragraph, id);
    return source.slice(0, at) + text + source.slice(at);
};
// The fixture names the line by how many follow it. ArrowLeft moves by one character whatever the
// editor has measured of its lines, where ArrowUp can pass over one. Read the end in the current
// document, which may have gained letters since the fixture was written.
export const caretToStoryEnd = async (b, source) => {
    const after = source.slice(storyEnd(source)).split('\n').length - 1;
    const state = "document.querySelector('.cm-content').cmTile.root.view.state";
    const caret = () => b.evaluate(`${state}.selection.main.head`);
    await b.key('End', ['Control']);
    const end = await b.evaluate(
        `(()=>{const doc=${state}.doc;return doc.line(doc.lines-${after}).to})()`,
    );
    let at = await caret();
    while (at > end) {
        await b.key('ArrowLeft');
        const next = await caret();
        if (next >= at) throw Error(`ArrowLeft did not move toward the story at ${end} from ${at}`);
        at = next;
    }
    if (at !== end) throw Error(`the caret passed the story's end at ${end}: ${at}`);
};
// Places the source-editor caret at a byte-exact offset of an ASCII prefix; typed input follows.
export const caretAtOffset = (b, offset) =>
    b.evaluate(
        `(()=>{const v=document.querySelector('.cm-content').cmTile.root.view;v.dispatch({selection:{anchor:${offset}},userEvent:'select'});v.focus();})()`,
    );
// The text of the first story with that id in a converted example or fixture, with no framing.
export const storyBody = (source, id = 'text') => {
    const start = opened(source, id);
    if (start < 0 || source[start] !== '\n') throw Error(`No story ${id}`);
    return source.slice(start + 1, source.lastIndexOf('\n}'));
};
