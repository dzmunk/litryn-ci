import { test, mock } from 'node:test';
import assert from 'node:assert/strict';
import { createSchema } from './completion_schema';

function timed(name: string, run: () => Promise<void>) {
    return test(name, async () => {
        mock.timers.enable({ apis: ['setTimeout'] });
        try {
            await run();
        } finally {
            mock.timers.reset();
        }
    });
}

const answer = (name: string) => ({ commandSchema: JSON.stringify({ commands: [{ name }] }) });
timed(
    'Escape after a refused schema read cancels the retry, even if it is already in flight',
    async () => {
        let queries = 0;
        let opened = 0;
        let release!: (v: ReturnType<typeof answer>) => void;
        const host = {
            identity: () => 'book:1',
            query: () => {
                ++queries;
                if (queries === 1) return Promise.reject(Error('Source moved'));
                if (queries === 2)
                    return new Promise<ReturnType<typeof answer>>((resolve) => {
                        release = resolve;
                    });
                return Promise.resolve(answer('new'));
            },
        };
        const list = createSchema(host, () => opened++);
        list.refresh();
        mock.timers.tick(60);
        await Promise.resolve();
        mock.timers.tick(60);
        assert.equal(queries, 2);
        list.dismiss();
        list.refresh();
        mock.timers.tick(60);
        await Promise.resolve();
        release(answer('old'));
        await Promise.resolve();
        assert.equal(opened, 1);
        assert.equal(list.schema.commands[0].name, 'new');
    },
);
timed(
    'a late refusal cannot queue a dismissed list, and a pending timer can be cancelled',
    async () => {
        let queries = 0;
        const host = {
            identity: () => 'book:2',
            query: async () => {
                ++queries;
                throw Error('Source moved');
            },
        };
        let reopened = false;
        const list = createSchema(host, () => {
            reopened = true;
        });
        list.refresh();
        mock.timers.tick(60);
        list.dismiss();
        await Promise.resolve();
        mock.timers.tick(120);
        list.refresh();
        list.dismiss();
        mock.timers.tick(120);
        assert.equal(queries, 1);
        assert.equal(reopened, false);
    },
);
timed(
    'source moving during a read retries for the new identity and never shows the old schema',
    async () => {
        let identity = 'book:3';
        const host = { identity: () => identity, query: async () => answer(identity) };
        const seen: string[] = [];
        const list = createSchema(host, () => seen.push(list.schema.commands[0].name));
        list.refresh();
        mock.timers.tick(60);
        identity = 'book:4';
        await Promise.resolve();
        assert.deepEqual(seen, []);
        mock.timers.tick(60);
        await Promise.resolve();
        assert.deepEqual(seen, ['book:4']);
    },
);
