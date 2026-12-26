import { VERSION } from './protocol_constants.mjs';
import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { ProtocolWorker } from './protocol_stream.mjs';
export class EditorWorker extends ProtocolWorker {
    constructor(executable, args, protocol = VERSION) {
        if (protocol !== VERSION) throw Error('Unsupported worker protocol');
        const child = spawn(executable, args, { stdio: ['pipe', 'pipe', 'pipe'] });
        super(
            (frame) => child.stdin.write(frame),
            () => child.kill(),
            protocol,
            (bytes) => createHash('sha256').update(bytes).digest(),
        );
        this.child = child;
        child.stdout.on('data', (chunk) => this.receive(chunk));
        child.stderr.on('data', (chunk) => process.stderr.write(chunk.subarray(0, 4096)));
        child.on('error', (error) => this.fail(error.message));
        child.on('exit', () => this.fail('Native editor worker disconnected'));
        child.stdin.on('error', () => this.fail('Native editor worker input disconnected'));
    }
}
export { encodeChanges } from './protocol.mjs';
