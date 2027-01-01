// The notice over the pages (index.html): they are out of date, and Retry renders them again, or the
// document's Lua has not run, and Trust runs it. What Trust runs File › Dependencies says, with the
// same button.
import type { EditorPorts } from '../../editor_ports';
import { say } from '../../messages/say';
import { bar } from '../kit/barred';
import { setBusy, setHidden } from '../kit/dom';

type Session = Pick<EditorPorts, 'current' | 'trustWaiting' | 'disconnected' | 'sourceComposition'>;

/** Until when Trust cannot act, or ''. */
const trustWaits = (session: Session) =>
    session.trustWaiting
        ? 'Trusting after this update…'
        : session.disconnected
          ? 'Trust after reconnecting'
          : session.sourceComposition
            ? 'Trust after composing'
            : '';

const write = (element: Element, text: string) => {
    if (element.textContent !== text) element.textContent = text;
};

/** The notice of `page`: called with the session, and whether its pages are out of date, it shows
 * what they need. A press on Trust that waits for the update is the kit's loading state (one is
 * enough); while Trust cannot act, its label says until when. */
export function pageNotice(page: ParentNode) {
    const part = (selector: string) => page.querySelector<HTMLElement>(selector)!;
    const notice = part('#stale-banner'),
        text = part('#stale-text'),
        retry = part('[data-run="session.render"]'),
        what = part('#trust-what'),
        trusts = page.querySelectorAll<HTMLButtonElement>('[data-run="session.trust"]');
    return (session: Session, failed: boolean) => {
        const trusted = !!session.current?.authorized;
        setHidden(notice, !failed && trusted);
        write(text, say(failed ? 'editor.preview-outdated' : 'editor.lua-not-run'));
        setHidden(retry, !failed);
        setHidden(what, trusted);
        const waits = trustWaits(session);
        for (const trust of trusts) {
            setHidden(trust, trusted);
            setBusy(trust, !!session.trustWaiting);
            write(trust, waits || 'Trust and run this document');
            bar(trust, waits);
        }
    };
}
