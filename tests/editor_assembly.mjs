// Real composition code with small owner adapters; no DOM or duplicate state machine.
import assert from 'node:assert/strict';
import path from 'node:path';
import { build } from '../apps/editor/node_modules/esbuild/lib/main.js';
const load = async (entry, plugins = []) => {
    const bundle = await build({
        entryPoints: [entry],
        bundle: true,
        platform: 'node',
        format: 'esm',
        write: false,
        plugins,
    });
    return import(
        'data:text/javascript;base64,' +
            Buffer.from(bundle.outputFiles[0].contents).toString('base64')
    );
};
const { startEditor } = await load('apps/editor/src/assembly.ts');

let owner = 1,
    reads = 0,
    connected = 0,
    shared;
const object = {},
    method = () => object,
    symbol = Symbol('owned'),
    events = [];
const first = Object.defineProperties(
    {},
    {
        value: {
            get() {
                reads++;
                return owner;
            },
            set(value) {
                owner = value;
            },
            enumerable: true,
            configurable: true,
        },
        readonly: {
            get() {
                reads++;
                return object;
            },
            enumerable: false,
            configurable: false,
        },
        object: { value: object, writable: false, enumerable: false, configurable: true },
        method: { value: method, writable: true, enumerable: true, configurable: false },
        [symbol]: { value: object, writable: false, enumerable: false, configurable: false },
    },
);
let finish;
const connection = new Promise((resolve) => {
    finish = resolve;
});
const result = startEditor([
    (ports) => {
        shared = ports;
        events.push('first');
        return first;
    },
    (ports) => {
        assert.equal(ports, shared);
        assert.equal(reads, 0, 'Installing accessors must not read them');
        for (const key of Reflect.ownKeys(first))
            assert.deepEqual(
                Object.getOwnPropertyDescriptor(ports, key),
                Object.getOwnPropertyDescriptor(first, key),
            );
        events.push('second');
        return { later: () => ports.last() };
    },
    (ports) => {
        assert.equal(ports, shared);
        events.push('third');
        return {
            last: () => object,
            connect() {
                assert.equal(this, shared);
                assert.deepEqual(events, ['first', 'second', 'third']);
                assert.equal(ports.later(), object, 'Delayed reference reaches the later provider');
                assert.equal(reads, 0);
                connected++;
                return connection;
            },
        };
    },
]);
assert.equal(result, connection, 'Startup forwards the original connection promise');
assert.equal(connected, 1);
assert.equal(reads, 0);
assert.equal(shared.value, 1);
owner = 2;
assert.equal(shared.value, 2);
shared.value = 3;
assert.equal(owner, 3);
assert.equal(shared.readonly, object);
assert.throws(() => {
    shared.readonly = {};
}, TypeError);
assert.equal(shared.object, object);
assert.equal(shared.method, method);
assert.equal(shared[symbol], object);
finish();
await result;
assert.equal(connected, 1);
console.log(
    'PASS assembly descriptors, live owner state, identities, forward references and startup order',
);

// Configurable properties would silently overwrite without the explicit guard.
for (const key of ['owned', Symbol('duplicate')]) {
    let calls = 0,
        sideEffects = 0,
        rejectedPorts;
    const existing = { identity: 'first' };
    assert.throws(
        () =>
            startEditor([
                (ports) => {
                    rejectedPorts = ports;
                    return {
                        [key]: existing,
                        connect() {
                            calls++;
                            return Promise.resolve();
                        },
                    };
                },
                () => {
                    sideEffects++;
                    return { newMember: true, [key]: { identity: 'second' } };
                },
                () => {
                    assert.fail('Factories after a conflict must not run');
                },
            ]),
        { message: `Duplicate editor port: ${String(key)}` },
    );
    assert.equal(calls, 0);
    assert.equal(sideEffects, 1, 'Refusal does not roll back factory side effects');
    assert.equal(rejectedPorts[key], existing);
    assert.equal(Object.hasOwn(rejectedPorts, 'newMember'), false);
}
let calls = 0;
const failure = Error('factory failed');
assert.throws(
    () =>
        startEditor([
            () => ({
                connect() {
                    calls++;
                    return Promise.resolve();
                },
            }),
            () => {
                throw failure;
            },
        ]),
    (error) => error === failure,
);
assert.equal(calls, 0);
const rejection = Error('connection failed'),
    failedConnection = Promise.reject(rejection);
assert.equal(
    startEditor([
        () => ({
            connect() {
                calls++;
                return failedConnection;
            },
        }),
    ]),
    failedConnection,
);
await assert.rejects(failedConnection, (error) => error === rejection);
assert.equal(calls, 1);
console.log(
    'PASS duplicate ownership and failed assembly prevent startup; connection failure propagates',
);

// Exercise the actual app registry/startup with factory adapters. Its real output
// types are checked separately by tsc; these adapters check wiring, not controller behavior.
const names = [
    'createUi',
    'createActions',
    'createSourceEditor',
    'createPublicationController',
    'createVisualInput',
    'createFileOperations',
    'createDependencies',
    'createTransport',
    'createSession',
    'createLocalRecovery',
    'createPublishing',
];
const files = [
    'ui',
    'actions',
    'source_editor',
    'publication_controller',
    'visual_input',
    'file_operations',
    'dependencies',
    'transport',
    'session',
    'local_recovery',
    'publishing',
];
const registryEvents = [],
    registryPorts = [];
let registryConnections = 0;
const adapters = Object.fromEntries(
    names.map((name) => [
        name,
        (ports) => {
            registryEvents.push(name);
            registryPorts.push(ports);
            return {
                [name]: name,
                ...(name === 'createSession'
                    ? {
                          connect() {
                              registryConnections++;
                              assert.deepEqual(registryEvents, names);
                              assert.deepEqual(
                                  names.map((key) => ports[key]),
                                  names,
                                  'All providers installed before connection',
                              );
                              return Promise.resolve();
                          },
                      }
                    : {}),
            };
        },
    ]),
);
const adapterKey = Symbol.for('litryn.assembly-test-factories');
assert.equal(Object.hasOwn(globalThis, adapterKey), false);
globalThis[adapterKey] = adapters;
try {
    const modules = new Map(
        files.map((file, i) => [path.resolve(`apps/editor/src/${file}.ts`), names[i]]),
    );
    const app = await load('apps/editor/src/app.ts', [
        {
            name: 'factory-adapters',
            setup(builder) {
                builder.onLoad({ filter: /\.ts$/ }, (args) => {
                    const name = modules.get(args.path);
                    if (name)
                        return {
                            contents: `export const ${name}=globalThis[Symbol.for('litryn.assembly-test-factories')].${name};`,
                            loader: 'ts',
                        };
                });
            },
        },
    ]);
    assert.deepEqual(
        app.editorFactories,
        names.map((name) => adapters[name]),
    );
    assert.equal(registryConnections, 1);
    assert.equal(registryPorts.length, 11);
    for (const ports of registryPorts) assert.equal(ports, registryPorts[0]);
} finally {
    delete globalThis[adapterKey];
}
console.log(
    'PASS actual editor registry: eleven current factories, shared ports and one final connection',
);
