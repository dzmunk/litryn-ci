// The page's text as what is chosen: its caret or range as last shown, until an object, a page or
// the document is chosen instead, whose caret then goes (EDITOR_APP "One tool for text and
// objects").
type Preview = NonNullable<Window['litrynPreview']>;

interface PageTextPorts {
    readonly frame: Pick<HTMLIFrameElement, 'contentWindow'>;
    /** Whether a change is given, typed or on its way. */
    readonly landing: boolean;
    /** Whether the page shows the source as it is. */
    upToDate(): boolean;
}

/** `typing`: whether letters typed on the page, or a composition, are still to land. */
export function pageTextChoice(ports: PageTextPorts, typing: () => boolean) {
    const preview = () => ports.frame.contentWindow?.litrynPreview;
    let shown: ReturnType<Preview['selectionState']> | null = null;
    // Something else was chosen: a caret that comes with a publication goes too, an Undo's given
    // before the choice or that of letters landing, until the person places one or, once all that
    // has landed, does anything else.
    let left = false;
    /** Something else is chosen. */
    function leave() {
        left = true;
        shown = null;
        // Letters landing need the place they were typed at: its caret goes once they have.
        if (!typing()) preview()?.clearSelection?.();
    }
    return {
        leave,
        /** The person has pressed or typed anywhere. */
        acted() {
            if (ports.upToDate() && !ports.landing && !typing()) left = false;
        },
        /** Another document is shown. */
        forget() {
            shown = null;
            left = false;
        },
        /** The caret or range the text holds, as last shown while the page is not up to date. */
        selection() {
            if (ports.upToDate()) shown = preview()?.selectionState() ?? null;
            if (left && shown?.nativeSelection)
                if (shown.brought || typing()) leave();
                else left = false;
            return shown;
        },
    };
}
