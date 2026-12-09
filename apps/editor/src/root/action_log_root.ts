// The editor's action log (core/action_log.ts) wired to the session and the command registry,
// and Help › Report a Problem's saving of it (core/action_report.ts, loaded when first chosen).
import { menuBar } from '../commands/menus';
import type { Registry } from '../commands/registry';
import { type ActionLog, createActionLog } from '../core/action_log';
import type { Parts } from './services';

/** The log, reading the services when an action is recorded; `recording` gives it the registry,
 * every command it runs (from a menu, a button or a key) recorded first. */
export function createEditorActionLog(parts: () => Partial<Parts>) {
    let commands: Registry | null = null;
    const log = createActionLog({
        current: () => parts().session?.current ?? null,
        idle: () => {
            const { session, source, input } = parts();
            return (
                !!session &&
                !session.busy &&
                !session.pending.length &&
                !source?.composing &&
                !input?.continuation.active
            );
        },
        command: (id) => {
            const spec = commands?.spec(id);
            const menu = menuBar.find((m) => m.items.includes(id));
            return {
                ...(menu && spec?.menuTest ? { menu: menu.test, test: spec.menuTest } : {}),
                ...(spec?.keys?.[0] ? { keys: spec.keys[0] } : {}),
            };
        },
    });
    const recording = (registry: Registry) => {
        const run = registry.run;
        registry.run = (id, arg) => {
            log.command(id);
            return run(id, arg);
        };
        return (commands = registry);
    };
    return { ...log, recording };
}

/** Saves the report for the current document: its file name, or null with none. */
export async function reportProblem(log: ActionLog, parts: Parts) {
    const current = parts.session.current;
    if (!current) return null;
    const { saveProblemReport } = await import('../core/action_report');
    return saveProblemReport(
        log,
        current,
        document.documentElement.dataset.litrynBrowserOwned === 'true',
    );
}
