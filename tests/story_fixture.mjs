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
// Moves a source-editor caret from the end of a document to the end of its last story's body,
// counting the lines after that story's closing brace in the source it shows.
export const caretToStoryEnd = async (b, source) => {
    const after = source.slice(storyEnd(source)).split('\n').length - 1;
    await b.key('End', ['Control']);
    for (let i = 0; i < after; i++) await b.key('ArrowUp');
    await b.key('End');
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
