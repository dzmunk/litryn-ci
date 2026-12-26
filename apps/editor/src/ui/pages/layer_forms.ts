// Layers' Rename, Move By and Move Into Group forms: each shows under the list only when a row's
// menu asks for it (Rename…, Move By…, Move Into Group…), its field taking the keyboard, as a
// dialog would; it hides again when it is sent (a refusal shows in the panel's status line), on
// Escape, or when another row is chosen.
const FORMS = {
    rename: 'layers-rename-form',
    move: 'layers-move-form',
    into: 'layers-reparent-form',
} as const;

type LayerForm = keyof typeof FORMS;

export function layerForms(doc: Document) {
    const forms = Object.values(FORMS).map((id) => doc.getElementById(id) as HTMLFormElement);
    const hide = () => forms.forEach((form) => (form.hidden = true));
    hide();
    for (const form of forms) {
        form.addEventListener('submit', () => queueMicrotask(hide));
        form.addEventListener('keydown', (event) => {
            if (event.key !== 'Escape') return;
            event.preventDefault();
            event.stopPropagation();
            hide();
        });
    }
    return {
        hide,
        show(which: LayerForm) {
            hide();
            const form = doc.getElementById(FORMS[which]) as HTMLFormElement;
            form.hidden = false;
            const field = form.querySelector<HTMLInputElement | HTMLSelectElement>('input, select');
            field?.focus();
            if (field instanceof HTMLInputElement) field.select();
        },
    };
}
