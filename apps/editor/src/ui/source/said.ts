// What the language service says of a name or an option, drawn: paragraphs with a blank line
// between them, code in backticks. It writes no other Markdown (app/language_meaning.c).
import { make } from '../kit/dom';

function drawn(paragraph: string) {
    const p = make('p', 'completion__said');
    // Text, a run of backticks, the code between it and the next such run, text again.
    paragraph.split(/(`+)(.+?)\1/s).forEach((part, i) => {
        if (i % 3 === 0) p.append(part);
        // Code that holds a backtick itself has a space on each side.
        if (i % 3 === 2)
            p.append(
                make('code', 'completion__code', part.includes('`') ? part.slice(1, -1) : part),
            );
    });
    return p;
}

export const said = (text: string) => text.split('\n\n').filter(Boolean).map(drawn);
