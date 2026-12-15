// A typed command's one exchange (EDITOR_APP "Rendering ahead"): the command's reply, then the
// render of the revision it made, then that render's publication update, written as parts of one
// response as each is ready. Both hosts answer through these; the page reads them in
// src/exchange.ts. The update is the one `update.bin` serves for the base the command named, so
// the page installs it without asking again (PUBLISHING "Update transport").
//
// A part is its kind (one byte), its length (four bytes, big-endian) and its bytes:
// - `reply`: the command's reply, as the command route answers it, after its `Server-Timing`
//   value and a newline;
// - `render`: the render's reply, as the render route answers it, in the same form;
// - `update`: the render's publication update: its `update.bin` headers as one JSON object and a
//   newline, then its bytes;
// - `refused`: why the render failed.
import { Buffer } from 'buffer';
import { serverTiming } from './protocol_stream.mjs';

export const EXCHANGE_TYPE = 'application/vnd.litryn.exchange-v1';
export const PART = { reply: 1, render: 2, refused: 3, update: 4 };

/** A part's header and bytes, as the pieces to write. */
export function part(kind, bytes) {
    if (bytes.length > 0xffffffff) throw Error('Exchange part too long');
    const header = Buffer.alloc(5);
    header[0] = kind;
    header.writeUInt32BE(bytes.length, 1);
    return [header, bytes];
}

/** An update part's pieces, its bytes as `update.bin` sends them (a complete transfer's parts
 * never joined); null when one part cannot hold it, and the page then asks `update.bin`. */
function updatePart(update) {
    const headers = Buffer.from(JSON.stringify(update.headers) + '\n'),
        length = headers.length + update.length;
    if (length > 0xffffffff) return null;
    const header = Buffer.alloc(5);
    header[0] = PART.update;
    header.writeUInt32BE(length, 1);
    return [header, headers, ...update.parts];
}

const timed = (kind, timing, text) => part(kind, Buffer.from(`${timing}\n${text}`));

/** The render a command asks its exchange to carry: its form and the base its update may be a
 * delta against; null when it asks none. */
export function renderAsked(body) {
    const asked = body?.render;
    if (asked === undefined) return null;
    if (
        typeof asked !== 'object' ||
        asked === null ||
        typeof asked.sections !== 'boolean' ||
        (asked.base !== undefined &&
            (typeof asked.base !== 'string' || !/^[1-9][0-9]{0,19}$/.test(asked.base)))
    )
        throw Error('Invalid exchange request');
    return { sections: asked.sections, base: asked.base };
}

/** Answers a command whose exchange carries its render. `write` takes the pieces ready together;
 * `carry` is false on a host that renders only on request (`LITRYN_RENDER_AHEAD=off`), whose
 * exchange then holds the reply alone. `before` runs before the render reaches the worker; a
 * sectioned render's update for the named base follows it. The exchange is one dispatch: a
 * request made meanwhile is served after its render and update. */
export const answerExchange = (exchange) =>
    exchange.session.serve((post) => answer({ ...exchange, post }), exchange.gone);

async function answer({
    session,
    post,
    updates,
    sourceDeltas,
    worker,
    body,
    source,
    asked,
    carry,
    write,
    before,
}) {
    let started = performance.now();
    const reply = await post('command', body);
    let replacing = performance.now();
    const replied = sourceDeltas.reply(reply, source);
    let encoding = performance.now();
    let text = JSON.stringify(replied);
    write(
        timed(
            PART.reply,
            serverTiming(worker, started, [
                ['source', encoding - replacing],
                ['json', performance.now() - encoding],
            ]),
            text,
        ),
    );
    // A failed command, or one that committed nothing, has no render of its own.
    if (!carry || reply.status || !reply.committed) return;
    started = performance.now();
    let rendered;
    try {
        await before?.();
        rendered = await post('render', {
            writer: body.writer,
            page: body.page,
            viewport: body.viewport,
            document: reply.document,
            revision: reply.revision,
            sections: asked.sections,
        });
        replacing = performance.now();
        // The page holds the reply's source now.
        const again = sourceDeltas.reply(rendered, replied.sourceName ?? source);
        encoding = performance.now();
        text = JSON.stringify(again);
        write(
            timed(
                PART.render,
                serverTiming(worker, started, [
                    ['source', encoding - replacing],
                    ['json', performance.now() - encoding],
                ]),
                text,
            ),
        );
    } catch (error) {
        write(part(PART.refused, Buffer.from(String(error.message).slice(0, 512))));
        return;
    }
    // The render's update for the base the command named, which the page installs next.
    const artifact = session.artifact;
    if (
        asked.sections &&
        artifact?.sections &&
        rendered.preview === 'current' &&
        rendered.artifact?.publication === artifact.publication &&
        rendered.artifact.generation === artifact.generation
    ) {
        const pieces = updatePart(updates.serve(artifact, asked.base));
        if (pieces) write(pieces);
    }
}
