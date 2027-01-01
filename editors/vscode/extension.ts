// Litryn in VS Code: starts `litryn lsp`, which answers about every document open in it
// (docs/PUBLISHING_SDK.md, Language server).
import { type ChildProcess, spawn } from 'node:child_process';
import { type ExtensionContext, window, workspace } from 'vscode';
import { LanguageClient } from 'vscode-languageclient/node';

/** `litryn lsp`, the program where the setting says it is. */
function server(): Promise<ChildProcess> {
    const path = workspace.getConfiguration('litryn').get('path', 'litryn'),
        child = spawn(path, ['lsp']);
    return new Promise((resolve, reject) => {
        child.once('spawn', () => resolve(child));
        child.once('error', ({ message }) =>
            reject(
                Error(`${message}. Say in the setting litryn.path where the program litryn is.`),
            ),
        );
    });
}

/** The client of the server that was started last; none where that failed, as the client says. */
let running: Promise<LanguageClient | undefined> = Promise.resolve(undefined);

/** Resolves once that has ended; one that has crashed has nothing left to end. */
const stop = async () => (await running)?.dispose().catch(() => undefined);

export function activate({ subscriptions }: ExtensionContext) {
    const outputChannel = window.createOutputChannel('Litryn', { log: true });
    const start = () => {
        const stopped = stop();
        running = stopped.then(async () => {
            const client = new LanguageClient('litryn', 'Litryn', server, {
                documentSelector: [
                    { language: 'litryn', scheme: 'file' },
                    { language: 'litryn', scheme: 'untitled' },
                ],
                synchronize: { configurationSection: 'litryn' },
                outputChannel,
            });
            return client.start().then(
                () => client,
                () => undefined,
            );
        });
    };
    start();
    subscriptions.push(
        outputChannel,
        workspace.onDidChangeConfiguration((change) => {
            if (change.affectsConfiguration('litryn.path')) start();
        }),
    );
}

export const deactivate = stop;
