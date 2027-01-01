// Ctrl+click (Cmd on a Mac) on a name in Source shows where it is declared, as Word follows a link.
import { EditorView } from '@codemirror/view';

/** The press has put the caret at the name by then. */
export const declarationOnPress = (show: () => void) =>
    EditorView.domEventHandlers({
        click({ button, ctrlKey, metaKey }, { state }) {
            if (button || !(ctrlKey || metaKey) || !state.selection.main.empty) return false;
            show();
            return true;
        },
    });
