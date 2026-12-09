// The inspection reader's interface version, read from its one source, cli/inspection_abi.h: the
// editor's build and server refuse reader assets that record another, and the reader's tests
// require the reader to return it.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export function inspectionAbi() {
    const header = path.join(
        path.dirname(fileURLToPath(import.meta.url)),
        '../cli/inspection_abi.h',
    );
    const match = /^#define LITRYN_INSPECTION_ABI (\d+)$/m.exec(fs.readFileSync(header, 'utf8'));
    if (!match) throw Error(`No LITRYN_INSPECTION_ABI in ${header}`);
    return Number(match[1]);
}
