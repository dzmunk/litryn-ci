// Run by VS Code in its extension host, over a copy of examples/book (../test.mjs): what the
// extension brings it.
const assert = require('node:assert/strict');
const {
    ConfigurationTarget,
    Selection,
    Uri,
    commands,
    languages,
    window,
    workspace,
} = require('vscode');

const file = (name) => Uri.joinPath(workspace.workspaceFolders[0].uri, name);
const ask = (what, ...of) => commands.executeCommand(`vscode.execute${what}Provider`, ...of);
const set = (name, value, target = ConfigurationTarget.Workspace) =>
    workspace.getConfiguration('litryn').update(name, value, target);

/** Waits until `read` gives `wanted`, twenty seconds at most. */
async function until(read, wanted) {
    for (let i = 0; i < 400 && read() !== wanted; ++i)
        await new Promise((resolve) => setTimeout(resolve, 50));
    assert.equal(read(), wanted);
}

/** A document's problems, once their numbers are `codes`. */
async function told(uri, ...codes) {
    const problems = () => languages.getDiagnostics(uri);
    await until(() => String(problems().map(({ code }) => code)), String(codes));
    return problems();
}

exports.run = async () => {
    const one = file('chapters/one.litryn'),
        two = file('chapters/two.litryn'),
        editor = await window.showTextDocument(one),
        { document } = editor;
    const placeOf = (text, further = 0) =>
        document.positionAt(document.getText().indexOf(text) + further);
    const write = (before, text) => editor.edit((edit) => edit.insert(placeOf(before), text));

    // The chapter is read as a part of its book, whose other chapter has the heading `tide`.
    await write('Below the weir', '\\strng{Soft}, as \\ref(tide) says. ');
    const [problem] = await told(one, 2005);
    assert.match(problem.message, /did you mean `\\strong`/);
    const fixes = await ask('CodeAction', one, problem.range),
        titled = (title) => fixes.find((fix) => fix.title === title);
    assert(titled('Remove the command and keep its text'));
    assert(titled('Use \\strong').isPreferred);
    assert(await workspace.applyEdit(titled('Use \\strong').edit));
    assert(document.getText().includes('\n\\strong{Soft}, as \\ref(tide) says. Below'));
    await told(one);

    const id = placeOf('(tide)', 1),
        ids = await ask('CompletionItem', one, id),
        [leads] = await ask('Definition', one, id),
        [says] = await ask('Hover', one, placeOf('\\heading', 2)),
        call = await ask('SignatureHelp', one, id);
    assert(ids.items.some(({ label }) => (label.label ?? label) === 'sea-wall'));
    assert.equal(String(leads.targetUri ?? leads.uri), String(two));
    assert.match(says.contents[0].value, /heading/);
    assert.match(call.signatures[0].label, /\\ref/);
    const [river] = await ask('DocumentSymbol', one);
    assert.deepEqual(
        river.children.map(({ name }) => name),
        ['The weir', 'The ford'],
    );
    assert((await ask('FoldingRange', one)).length > 2);

    // What it needs no server for: colours, here of the file as saved, words and comments.
    const colours = await commands.executeCommand('_workbench.captureSyntaxTokens', one),
        colour = (text) => colours.find(({ c }) => c === text)?.t ?? '';
    assert.match(colour('\\heading'), /entity\.name\.function/);
    assert.match(colours[0].t, /comment\.line/);
    const other = await workspace.openTextDocument(two),
        wall = other.positionAt(other.getText().indexOf('sea-wall') + 1);
    assert.equal(other.getText(other.getWordRangeAtPosition(wall)), 'sea-wall');
    const path = placeOf('Where the path'),
        begins = () => document.lineAt(path).text.slice(0, 8);
    editor.selection = new Selection(path, path);
    await commands.executeCommand('editor.action.commentLine');
    await until(begins, '-- Where');
    await commands.executeCommand('undo');
    await until(begins, 'Where th');

    // A text that is no file yet is a document by itself.
    const lone = await workspace.openTextDocument({
        language: 'litryn',
        content: '\\paginate(a){\\nosuch{x}}\n',
    });
    await told(lone.uri, 2005);

    // Of two documents that use the chapter the setting names the one it is read in.
    const alone = '\\include("chapters/one.litryn")\n';
    await workspace.fs.writeFile(file('other.litryn'), Buffer.from(alone));
    await set('main', 'other.litryn');
    await told(one, 2001);
    await set('main', undefined);
    await told(one);

    // The program is the one the setting names, from when it is set.
    await write('Below the weir', '\\nosuch{Then} ');
    await told(one, 2005);
    await set('path', '/nowhere/litryn', ConfigurationTarget.Global);
    await told(one);
    await set('path', process.env.LITRYN, ConfigurationTarget.Global);
    await told(one, 2005);
};
