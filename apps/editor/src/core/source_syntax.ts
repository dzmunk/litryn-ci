import { StreamLanguage } from '@codemirror/language';

// Approximate highlighting only; the native parser owns the grammar. A
// literal group [=*[ ... ]=*] after a command name or inside its options is
// opaque data until the same-level closer, even across lines.
type LitrynLine = { level: number; command: boolean; depth: number };
export const litrynSyntax = StreamLanguage.define<LitrynLine>({
    startState: () => ({ level: -1, command: false, depth: 0 }),
    token(stream, state) {
        if (state.level >= 0) {
            const closer = new RegExp(`\\]={${state.level}}\\]`);
            const at = stream.string.slice(stream.pos).search(closer);
            if (at < 0) stream.skipToEnd();
            else {
                stream.pos += at + state.level + 2;
                state.level = -1;
            }
            return 'string';
        }
        // StringStream.match searches the rest of the line, then discards any
        // match away from the cursor. Anchor each token at the cursor.
        // A comment opens only where -- begins a line after optional spaces/tabs.
        if (stream.sol() && stream.match(/^[ \t]*--/)) {
            stream.skipToEnd();
            return 'comment';
        }
        if (stream.eatSpace()) return null;
        const opener = (state.command || state.depth > 0) && stream.match(/^\[(=*)\[/);
        if (opener) {
            state.level = (opener as RegExpMatchArray)[1].length;
            state.command = false;
            return 'string';
        }
        if (
            stream.match(
                /^\\[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)*/,
            )
        ) {
            state.command = true;
            return 'keyword';
        }
        if ((state.command || state.depth > 0) && stream.eat('(')) {
            state.depth++;
            state.command = false;
            return null;
        }
        if (state.depth > 0 && stream.eat(')')) {
            state.command = --state.depth === 0;
            return null;
        }
        state.command = false;
        if (stream.match(/^"(?:[^"\\]|\\.)*"/)) return 'string';
        if (stream.match(/^\b\d+(?:\.\d+)?(?:pt|in|mm|cm)?\b/)) return 'number';
        if (state.depth > 0 && stream.match(/^#[\da-f]{6}\b/i)) return 'number';
        // Plain text has no token boundaries until a command, quote, number,
        // colour or delimiter. Leave that character for the next turn.
        if (!stream.match(/^[^"\\\d#()[\]]+/)) stream.next();
        return null;
    },
});
