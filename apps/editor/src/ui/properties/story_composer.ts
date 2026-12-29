// The story list can reach a refused story that has no caret or placed frame.
// Its reading belongs to one source revision and one entry of that list.
import { make } from '../kit/dom';
import { bar } from '../kit/barred';
import { storyNamed } from '../../edits/story_names';
import { say } from '../../messages/say';

interface Actions {
    source(): string;
    ready(): boolean;
    read(story: string): Promise<'paragraph' | 'line' | null>;
    change(story: string, value: string): Promise<void>;
    refresh(): void;
}

export function storyComposerControl(
    form: HTMLFormElement,
    list: HTMLSelectElement,
    actions: Actions,
) {
    const label = make('label');
    const select = make('select');
    select.dataset.test = 'composer.choice';
    select.id = label.htmlFor = 'publishing-composer';
    select.disabled = true;
    select.add(new Option('Paragraph-wide', 'paragraph'));
    select.add(new Option('Line-oriented', 'line'));
    form.append(label, select);
    let writing = false;
    const { request, barred, reset } = composerReading(list, select, actions, () => writing);
    const change = async () => {
        if (writing || barred() || select.disabled) return;
        writing = true;
        try {
            await actions.change(list.value, select.value);
        } finally {
            writing = false;
            reset();
            actions.refresh();
            void request();
        }
    };
    list.addEventListener('blur', () => void request());
    select.addEventListener('change', () => void change());
    form.addEventListener('submit', (event) => {
        event.preventDefault();
        void change();
    });
    return {
        request,
        /** `why` no story can be chosen now, '' when one can. */
        show(why: string) {
            const title = list.value ? `Story composer — ${list.value}` : 'Story composer';
            if (label.textContent !== title) label.textContent = title;
            bar(select, why || barred());
        },
    };
}

function composerReading(
    list: HTMLSelectElement,
    select: HTMLSelectElement,
    actions: Actions,
    writing: () => boolean,
) {
    let shown = '',
        attempted = '',
        tries = 0,
        reading = false;
    const wanted = () => (list.value ? `${actions.source()}:${list.value}` : '');
    // A canvas press chooses the story before it starts a gesture. A read at
    // that instant would make the session busy and end the gesture.
    const request = (): Promise<void> => Promise.resolve().then(read);
    async function read() {
        const key = wanted(),
            story = list.value;
        const waits = reading || writing() || document.activeElement === list || !actions.ready();
        if (!key || key === shown || waits || !storyNamed(story)) return;
        if (attempted !== key) {
            attempted = key;
            tries = 0;
        }
        if (tries >= 2) return;
        ++tries;
        reading = true;
        try {
            const value = await actions.read(story);
            if (key !== wanted()) return;
            if (value) {
                if (select.value !== value) select.value = value;
                shown = key;
                tries = 0;
            } else tries = 2;
        } catch {
            // Retry an interrupted read once. A refused story stays disabled.
        } finally {
            reading = false;
            actions.refresh();
            void request();
        }
    }
    return {
        request,
        /** Why the choice shown cannot be changed: '' once it is the story's own. */
        barred() {
            const key = wanted();
            if (shown && shown === key) return '';
            const refused = !storyNamed(list.value) || (attempted === key && tries >= 2);
            return say(refused ? 'properties.set-in-source' : 'properties.reading');
        },
        reset: () => {
            shown = '';
        },
    };
}
