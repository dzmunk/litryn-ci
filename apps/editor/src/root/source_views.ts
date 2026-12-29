// What the source projection renders with (core/source_projection.ts `SourceViews`): the completion
// list and the notes, a press on a name, long lines wrapped, the colours, and the find bar.
import type { Registry } from '../commands/registry';
import type { SourceViews } from '../core/source';
import type { EditorState } from '../state/slices';
import type { Store } from '../state/store';
import { completionOnInput } from '../ui/source/completion_loader';
import { declarationOnPress } from '../ui/source/declaration_press';
import { findBar, openReplace } from '../ui/source/find_bar';
import { sourceBlink, sourceHighlight, sourceTheme } from '../ui/source/highlight';
import { sourceWrapping } from '../ui/source/wrapping';
import type { Parts } from './services';

/** Made before the services in `parts` are there: each is read when it is needed. */
export function sourceViews(
    store: Store<EditorState>,
    parts: Pick<Parts, 'session' | 'source'>,
    commands: Pick<Registry, 'run'>,
): SourceViews {
    const view = () => (parts.source.ready ? parts.source.view : null);
    const wrapping = sourceWrapping(store, view);
    const completion = completionOnInput({
        view,
        composing: () => parts.source.composing,
        ask: (method, at) => parts.session.queryLanguage(`textDocument/${method}`, at),
    });
    const pressed = declarationOnPress(() => void commands.run('source.show-declaration', true));
    return {
        get extensions() {
            return [
                ...completion.extensions,
                pressed,
                wrapping.extension,
                sourceTheme,
                sourceBlink,
            ];
        },
        findBar,
        openReplace,
        highlight: sourceHighlight,
        typed: (state) => completion.typed(state),
    };
}
