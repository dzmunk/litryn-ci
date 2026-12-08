// A real child spawned by a non-main thread must be present in the census.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { Worker } from 'node:worker_threads';
import { once } from 'node:events';
import { processMemory } from './editor_process_memory.mjs';
const thread = new Worker(
    `
 const {parentPort}=require('node:worker_threads');
 const {spawn}=require('node:child_process');
 const child=spawn(process.execPath,['-e','console.log("ready");setInterval(()=>{},1000)'],{stdio:['ignore','pipe','inherit']});
 child.stdout.once('data',()=>parentPort.postMessage(child.pid));
 parentPort.once('message',()=>child.kill());
 child.once('exit',()=>parentPort.close());
`,
    { eval: true },
);
try {
    const [pid] = await once(thread, 'message');
    const mainChildren = (
        await fs.readFile(`/proc/${process.pid}/task/${process.pid}/children`, 'utf8')
    )
        .trim()
        .split(/\s+/)
        .map(Number);
    assert(
        !mainChildren.includes(pid),
        'The fixture exercises a child absent from main-thread children',
    );
    const sample = await processMemory();
    assert.equal(sample.processes, 2);
    assert.equal(sample.groups.auxiliary.processes, 1);
    assert(sample.groups.auxiliary.pss > 0);
    await assert.rejects(() => processMemory(-1), /unavailable/);
} finally {
    const exited = once(thread, 'exit');
    thread.postMessage('close');
    await exited;
}
assert.equal((await processMemory()).processes, 1, 'Closed child is absent from the next census');
console.log('PASS non-main-thread child census, unavailable root and child retirement');
