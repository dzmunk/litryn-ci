import { decodePublishing } from './publishing.mjs';
import { SOURCE_CHANGE, SOURCE_PIECES, encodedSource } from './source_delta.mjs';
import { Pieces } from './source_pieces.mjs';
import { Buffer } from 'buffer';
import { base64Encode } from './project.mjs';
import { compositionPartValue } from './composition_values.mjs';
import {
    FIELD,
    RESPONSE_WORDS,
    RESPONSE_HEADER as HEADER,
    LIMIT,
    RECORD,
    OP,
    COMPOSITION_FIELD,
    CARRIERS,
    EDIT_REFUSALS,
    PASTE_REASONS,
    TREE_REFUSALS,
    STAND_INS,
    FIT_OUTCOMES,
    FLOW_OUTCOMES,
    ALIGNMENTS,
    DIRECTIONS,
    COMPOSERS,
} from './protocol_constants.mjs';
const COMPOSITION_FIELDS = Object.keys(COMPOSITION_FIELD).length;
// One justification range from its three two's-complement words, each its exact source value.
const range = (fields, word, name) =>
    Object.fromEntries(
        ['min', 'desired', 'max'].map((part) => {
            const v = BigInt.asIntN(64, fields[FIELD[`${word}_${part}`]]);
            if (v < -2000000n || v > 2000000n) throw Error('Invalid composition range');
            return [part, compositionPartValue(`${name}.min`, v)];
        }),
    );
const FIELD_NAMES = Object.keys(FIELD);
// Whether operation `op`'s response, answered (status 0) or refused, may carry `field`: the
// protocol's `carriers` (protocol/editor_app.json) name the fields only some operations carry.
const carries = (field, op, answered) => {
    const run = CARRIERS.find(({ first, last }) => field >= first && field <= last);
    return !run || (run.operations.includes(op) && run.answered === answered);
};
// A field one of those operations always carries when answered.
const required = (field, op) =>
    CARRIERS.some(
        ({ first, last, operations, required }) =>
            required && field >= first && field <= last && operations.includes(op),
    );
// Every field only some operations carry is in no other's response, and in each answered one of
// those that always carry it.
function checkCarriers(fields, op) {
    const answered = fields[FIELD.status] === 0n;
    const invalid = (i) =>
        Error(`Invalid ${FIELD_NAMES[i].replaceAll('_', ' ')} for its operation`);
    for (const { first, last } of CARRIERS)
        for (let i = first; i <= last; i++)
            if (fields[i] !== 0n && !carries(i, op, answered)) throw invalid(i);
    for (const { first } of CARRIERS)
        if (answered && required(first, op) && fields[first] === 0n) throw invalid(first);
}
// The reply's atoms, three numbers each (unit, first byte, length): those it carries, between the
// ones it keeps of `base`'s at the start and, moved by the change in units and bytes, at the end
// (EDITOR_APP "Source replacements"). Each atom stands on a unit of the projection and within the
// source, in order.
function replacedAtoms(fields, records, count, base, bytes, text) {
    const keptStart = Number(fields[FIELD.atoms_kept_start]),
        keptEnd = Number(fields[FIELD.atoms_kept_end]),
        held = base ? base.atoms : [];
    if (
        (!base && (keptStart || keptEnd)) ||
        keptStart + keptEnd > held.length / 3 ||
        !Number.isSafeInteger(keptStart + keptEnd)
    )
        throw Error('Invalid native atoms');
    const units = base ? text.length - base.projection.length : 0,
        length = base ? bytes.length - base.bytes.length : 0;
    const atoms = new Array(3 * (keptStart + count + keptEnd));
    for (let i = 0; i < 3 * keptStart; i++) atoms[i] = held[i];
    for (let i = 0; i < count; i++)
        for (let k = 0; k < 3; k++)
            atoms[3 * (keptStart + i) + k] = Number(
                records.readBigUInt64BE(i * RECORD.atom + 8 * k),
            );
    for (let i = 0; i < keptEnd; i++) {
        const from = held.length - 3 * keptEnd + 3 * i,
            to = 3 * (keptStart + count + i);
        atoms[to] = held[from] + units;
        atoms[to + 1] = held[from + 1] + length;
        atoms[to + 2] = held[from + 2];
    }
    for (let i = 0; i < atoms.length; i += 3) {
        const [unit, byte, size] = [atoms[i], atoms[i + 1], atoms[i + 2]];
        if (
            !Number.isSafeInteger(unit) ||
            !Number.isSafeInteger(byte) ||
            !(size >= 1) ||
            unit >= text.length ||
            byte + size > bytes.length ||
            (i && (unit <= atoms[i - 3] || byte < atoms[i - 2] + atoms[i - 1]))
        )
            throw Error('Invalid native atoms');
    }
    return atoms;
}

// `base`: the source pieces of the last reply (its `SOURCE_PIECES`), which a reply after a
// source_replacements request replaces a range of (EDITOR_APP "Source replacements").
export function decodeResponse(b, { protocol, op, sections = false, base = null }) {
    if (b.length < HEADER) throw Error('Truncated worker header');
    const fields = Array.from({ length: RESPONSE_WORDS }, (_, i) => b.readBigUInt64BE(i * 8));
    if (fields[FIELD.version] === BigInt(protocol) && fields[FIELD.operation] === BigInt(op))
        checkCarriers(fields, op);
    const source = Number(fields[FIELD.source_length]),
        projection = Number(fields[FIELD.projection_length]),
        atomCount = Number(fields[FIELD.atom_count]),
        html = Number(fields[FIELD.paint_length]),
        diagnostic = Number(fields[FIELD.diagnostic_length]),
        problemCount = Number(fields[FIELD.problem_count]),
        notesLength = Number(fields[FIELD.problem_notes_length]),
        languageLength = Number(fields[FIELD.language_length]),
        lineCount = Number(fields[FIELD.line_count]),
        publishingLength = Number(fields[FIELD.publishing_length]),
        clipboardLength = Number(fields[FIELD.clipboard_length]),
        resourceLength = Number(fields[FIELD.resource_length]),
        factsLength = Number(fields[FIELD.facts_length]),
        schemaLength = Number(fields[FIELD.schema_length]),
        filesGeneration = Number(fields[FIELD.files_generation]),
        preflightLength = Number(fields[FIELD.preflight_length]),
        proofLength = Number(fields[FIELD.proof_length]),
        flowOutcome = Number(fields[FIELD.flow_outcome]);
    if (
        fields[FIELD.version] !== BigInt(protocol) ||
        fields[FIELD.operation] !== BigInt(op) ||
        flowOutcome >= FLOW_OUTCOMES.length ||
        fields[FIELD.flow_unplaced] > BigInt(Number.MAX_SAFE_INTEGER) ||
        fields[FIELD.fit_result] >= 1n << 24n ||
        fields[FIELD.fit_result] % 256n >= BigInt(FIT_OUTCOMES.length) ||
        source > Number.MAX_SAFE_INTEGER ||
        projection > Number.MAX_SAFE_INTEGER ||
        atomCount > Math.floor(0xffffffff / RECORD.atom) ||
        html > Number.MAX_SAFE_INTEGER ||
        publishingLength > Number.MAX_SAFE_INTEGER - html ||
        clipboardLength > Number.MAX_SAFE_INTEGER ||
        filesGeneration > Number.MAX_SAFE_INTEGER ||
        factsLength >
            Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength - resourceLength ||
        (factsLength && factsLength < 56) ||
        schemaLength >
            Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength - resourceLength ||
        resourceLength > Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength ||
        (resourceLength && resourceLength <= 32) ||
        clipboardLength > Number.MAX_SAFE_INTEGER - html - publishingLength ||
        preflightLength >
            Number.MAX_SAFE_INTEGER -
                html -
                publishingLength -
                clipboardLength -
                resourceLength -
                factsLength ||
        (preflightLength && preflightLength < 32) ||
        proofLength >
            Number.MAX_SAFE_INTEGER -
                html -
                publishingLength -
                clipboardLength -
                resourceLength -
                factsLength -
                preflightLength ||
        (proofLength && proofLength < 8) ||
        problemCount > LIMIT.problems ||
        notesLength > Number.MAX_SAFE_INTEGER ||
        notesLength % 8 !== 0 ||
        lineCount > LIMIT.lines ||
        HEADER +
            source +
            projection +
            atomCount * RECORD.atom +
            html +
            diagnostic +
            problemCount * RECORD.problem +
            notesLength +
            languageLength +
            lineCount * RECORD.line +
            publishingLength +
            clipboardLength +
            resourceLength +
            factsLength +
            schemaLength +
            preflightLength +
            proofLength !==
            b.length
    ) {
        throw Error('Contradictory worker response');
    }
    if (
        factsLength &&
        !b
            .subarray(b.length - factsLength, b.length - factsLength + 8)
            .equals(Buffer.from('LTF1LE\0\0'))
    )
        throw Error('Invalid canonical facts version');
    let preflight = null;
    if (preflightLength) {
        const data = b.subarray(b.length - preflightLength);
        const version = data.readBigUInt64BE(0),
            pages = Number(data.readBigUInt64BE(8)),
            stories = Number(data.readBigUInt64BE(16)),
            blocked = Number(data.readBigUInt64BE(24));
        if (
            version !== 1n ||
            !Number.isSafeInteger(pages) ||
            !Number.isSafeInteger(stories) ||
            preflightLength !== 32 + stories * 8 ||
            blocked > stories
        )
            throw Error('Invalid native preflight framing');
        const flags = Array.from({ length: stories }, (_, i) => data.readBigUInt64BE(32 + i * 8));
        if (
            flags.some((value) => value > 7n) ||
            flags.filter((value) => value !== 0n).length !== blocked
        )
            throw Error('Invalid native preflight flags');
        preflight = { pages, blocked, flags: flags.map(Number) };
    }
    // A proof answers with its file or its refusal: "LTXR1", then for each reason its problem code
    // and its place (UTF-16 from and to, 2^64 - 1 for none), 8 bytes each: what PDF/X-4 cannot
    // take and, for every format, a face whose licence keeps it out of output
    // (3360). A PDF/X-4 file written with warnings follows them: "LTXW1", their
    // number, then for each its code, its place and the ICC profile's version as its header
    // writes it.
    const proofStart = b.length - proofLength;
    const proofHead = proofLength ? b.subarray(proofStart, proofStart + 8) : null;
    const proofRefused =
        (op === OP.proof_pdf ||
            op === OP.proof_svg ||
            op === OP.proof_pdfx ||
            op === OP.proof_epub ||
            op === OP.proof_html) &&
        !!proofHead?.equals(Buffer.from('LTXR1\0\0\0', 'latin1')) &&
        (proofLength - 8) % 24 === 0;
    let pdfxWarnings = null,
        picturesAsText = null,
        fileStart = proofStart;
    // Reflowable output (EPUB, or the HTML as a ZIP archive) answers with how many pictures it
    // holds as their alternative text only, then its archive.
    const reflowable = op === OP.proof_epub || op === OP.proof_html;
    if (reflowable && proofLength) {
        if (proofLength < 20 || !proofHead.equals(Buffer.from('LTXA1\0\0\0', 'latin1')))
            throw Error('Invalid reflowable output');
        const count = b.readBigUInt64BE(proofStart + 8);
        if (count > BigInt(Number.MAX_SAFE_INTEGER)) throw Error('Invalid reflowable output');
        picturesAsText = Number(count);
        fileStart = proofStart + 16;
    }
    if (op === OP.proof_pdfx && proofHead?.equals(Buffer.from('LTXW1\0\0\0', 'latin1'))) {
        const count = proofLength >= 16 ? Number(b.readBigUInt64BE(proofStart + 8)) : 0;
        if (count < 1 || count > 64 || proofLength < 24 + count * 32)
            throw Error('Invalid PDF/X-4 warnings');
        pdfxWarnings = Array.from({ length: count }, (_, i) => {
            const at = proofStart + 16 + i * 32;
            const code = b.readBigUInt64BE(at),
                from = b.readBigUInt64BE(at + 8),
                to = b.readBigUInt64BE(at + 16),
                version = b.readBigUInt64BE(at + 24);
            const placed = from !== 0xffffffffffffffffn,
                major = Number(version >> 24n),
                minor = Number((version >> 20n) & 15n);
            if (
                code !== 4020n ||
                version > 0xffffffffn ||
                major !== 4 ||
                (minor !== 3 && minor !== 4) ||
                placed !== (to !== 0xffffffffffffffffn) ||
                (placed && (to < from || to > BigInt(Number.MAX_SAFE_INTEGER)))
            )
                throw Error('Invalid PDF/X-4 warnings');
            return {
                code: Number(code),
                from: placed ? Number(from) : null,
                to: placed ? Number(to) : null,
                version: `${major}.${minor}`,
            };
        });
        fileStart = proofStart + 16 + count * 32;
    }
    const fileHead = proofLength ? b.subarray(fileStart, fileStart + (reflowable ? 4 : 8)) : null;
    if (
        fileHead &&
        !proofRefused &&
        !fileHead.equals(
            reflowable
                ? Buffer.from('PK\x03\x04', 'latin1')
                : Buffer.from(
                      op === OP.proof_pdf
                          ? '%PDF-1.7'
                          : op === OP.proof_pdfx
                            ? '%PDF-1.6'
                            : '<svg xml',
                  ),
        )
    )
        throw Error('Invalid native proof format');
    let proofRefusal = null;
    if (proofRefused) {
        const data = b.subarray(b.length - proofLength + 8);
        proofRefusal = Array.from({ length: data.length / 24 }, (_, i) => {
            const code = data.readBigUInt64BE(i * 24),
                from = data.readBigUInt64BE(i * 24 + 8),
                to = data.readBigUInt64BE(i * 24 + 16);
            const placed = from !== 0xffffffffffffffffn;
            if (
                ((code < 3225n || code > 3234n || op !== OP.proof_pdfx) && code !== 3360n) ||
                placed !== (to !== 0xffffffffffffffffn) ||
                (placed && (to < from || to > BigInt(Number.MAX_SAFE_INTEGER)))
            )
                throw Error('Invalid proof refusal');
            return {
                code: Number(code),
                from: placed ? Number(from) : null,
                to: placed ? Number(to) : null,
            };
        });
    }
    if (fields[FIELD.trusted] > 2n) throw Error('Invalid native authorization field');
    for (const field of [
        FIELD.committed,
        FIELD.bom,
        FIELD.replayed,
        FIELD.has_selection,
        FIELD.saved,
        FIELD.exported,
    ]) {
        if (fields[field] > 1n) throw Error('Invalid native boolean field');
    }
    if (fields[FIELD.eol] > 2n || (fields[FIELD.format_flags] & ~3n) !== 0n)
        throw Error('Invalid native flag range');
    let offset = HEADER;
    const carried = b.subarray(offset, (offset += source)),
        projected = b.subarray(offset, (offset += projection)),
        atomRecords = b.subarray(offset, (offset += atomCount * RECORD.atom)),
        paint = b.subarray(offset, (offset += html)),
        message = b.subarray(offset, (offset += diagnostic)),
        problems = Array.from({ length: problemCount }, (_, i) => {
            const at = offset + i * RECORD.problem,
                problem = {
                    code: Number(b.readBigUInt64BE(at)),
                    from: Number(b.readBigUInt64BE(at + 8)),
                    to: Number(b.readBigUInt64BE(at + 16)),
                },
                none = 0xffffffffffffffffn,
                page = b.readBigUInt64BE(at + 24),
                frame = b.readBigUInt64BE(at + 32),
                command = b.readBigUInt64BE(at + 72),
                stands = b.readBigUInt64BE(at + 80);
            if (
                (command !== none && command > BigInt(problem.from)) ||
                stands >= BigInt(STAND_INS.length)
            )
                throw Error('Contradictory problem');
            // Where the command it is about begins, and what the pages show in its place.
            if (command !== none) problem.command = Number(command);
            if (stands) problem.stands = STAND_INS[Number(stands)];
            // Where the page marks it when no text stands in its place: its page, its frame
            // (null for the page's coordinates) and its box in layout units.
            if (page !== none)
                problem.mark = {
                    page: Number(page),
                    frame: frame === none ? null : Number(frame),
                    box: [0, 1, 2, 3].map(
                        (k) => Number(b.readBigInt64BE(at + 40 + 8 * k)) / 2 ** 32,
                    ),
                };
            return problem;
        });
    const decode = (value) => {
        try {
            return new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(value);
        } catch {
            throw Error('Invalid UTF-8 in native text field');
        }
    };
    // Then each problem's note, what `litryn compile` says after its text where the source before
    // it decides it: its length the record's last word, its bytes padded to eight with zeros, in
    // the records' order, filling the notes' length exactly.
    const notesEnd = offset + problemCount * RECORD.problem + notesLength;
    let noteAt = offset + problemCount * RECORD.problem;
    problems.forEach((problem, i) => {
        const length = b.readBigUInt64BE(offset + i * RECORD.problem + 88);
        if (length > BigInt(notesEnd - noteAt)) throw Error('Contradictory problem notes');
        const end = noteAt + Number(length),
            next = end + ((8 - (Number(length) % 8)) % 8);
        if (next > notesEnd || b.subarray(end, next).some((byte) => byte !== 0))
            throw Error('Contradictory problem notes');
        if (length) problem.note = decode(b.subarray(noteAt, end));
        noteAt = next;
    });
    if (noteAt !== notesEnd) throw Error('Contradictory problem notes');
    // A replacement's kept parts come from the base, whole otherwise.
    const replaces = fields[FIELD.source_replaces],
        [keptStart, keptEnd, , , unitsStart, unitsEnd] = [
            FIELD.source_kept_start,
            FIELD.source_kept_end,
            FIELD.projection_kept_start,
            FIELD.projection_kept_end,
            FIELD.projection_units_start,
            FIELD.projection_units_end,
        ].map((field) => fields[field]);
    if (replaces > 1n || (!replaces && (keptStart || keptEnd || unitsStart || unitsEnd)))
        throw Error('Invalid native source replacement');
    // The reply's own copy of what it carries, so its source never keeps the reply alive.
    let bytes, text, change;
    if (replaces) {
        if (!base) throw Error('Native source replacement without a base');
        const start = Number(keptStart),
            end = Number(keptEnd),
            from = Number(unitsStart),
            to = Number(unitsEnd);
        if (
            keptStart + keptEnd > BigInt(base.bytes.length) ||
            unitsStart + unitsEnd > BigInt(base.projection.length)
        )
            throw Error('Invalid native source replacement');
        // A source the reply keeps whole is the base's own pieces; any other keeps the base's
        // pieces outside the replaced range and adds the reply's middle (source_pieces.mjs).
        bytes =
            !carried.length && start + end === base.bytes.length
                ? base.bytes
                : base.bytes.replace(start, base.bytes.length - end, Buffer.from(carried));
        text =
            !projected.length && from + to === base.projection.length
                ? base.projection
                : base.projection.replace(from, base.projection.length - to, decode(projected));
        if (text.length !== Number(fields[FIELD.units])) throw Error('Invalid native projection');
        change = {
            base: base.bytes,
            from: start,
            to: base.bytes.length - end,
            projectionFrom: from,
            projectionTo: base.projection.length - to,
            projectionLength: base.projection.length,
        };
    } else {
        bytes = Pieces.bytes(Buffer.from(carried));
        text = Pieces.text(decode(projected));
    }
    const atoms = replacedAtoms(
        fields,
        atomRecords,
        atomCount,
        replaces ? base : null,
        bytes,
        text,
    );
    for (let i = FIELD.scope_paragraphs; i <= FIELD.scope_reserved_4; i++) {
        const v = fields[i];
        if (
            (i >= FIELD.scope_reserved_3 && v !== 0n) ||
            // A field's supplier: 0 engine, 1 document, 3 paragraph style, 4 local, 5 enclosing.
            (i >= FIELD.scope_field_0 && (v > 5n || v === 2n)) ||
            // A style's index + 1: styles have no ceiling.
            (i === FIELD.scope_style && v > BigInt(Number.MAX_SAFE_INTEGER)) ||
            (i === FIELD.scope_style_mixed && v > 1n) ||
            ((i === FIELD.scope_mixed || i === FIELD.scope_supplier_mixed) &&
                v >= 1n << BigInt(COMPOSITION_FIELDS))
        )
            throw Error('Invalid composition scope');
    }
    if (fields[FIELD.tree_refusal] >= BigInt(TREE_REFUSALS.length))
        throw Error('Invalid tree refusal');
    // Only a refused command names why a visual edit was refused.
    if (
        fields[FIELD.edit_refusal] >= BigInt(EDIT_REFUSALS.length) ||
        (fields[FIELD.edit_refusal] && fields[FIELD.status] === 0n)
    )
        throw Error('Invalid edit refusal');
    for (let i = FIELD.composition_reserved_8; i < FIELD.tree_refusal; i++)
        if (fields[i] !== 0n) throw Error('Invalid composition origin');
    // Any refused command may name its problem, one of the document's (protocol/problems.txt, 3001
    // to 3999), so no list here says which do: a list one of them were missing from would make its
    // refusal malformed, which ends the session.
    const problem = fields[FIELD.refusal_problem];
    if (problem && (fields[FIELD.status] === 0n || problem <= 3000n || problem >= 4000n))
        throw Error('Invalid refusal problem');
    // Each the engine's value of `align`, `direction` and `composer` (LANGUAGE §6).
    if (fields[FIELD.composition_justify] >= BigInt(ALIGNMENTS.length))
        throw Error('Invalid composition alignment');
    if (fields[FIELD.composition_direction] >= BigInt(DIRECTIONS.length))
        throw Error('Invalid composition direction');
    if (fields[FIELD.composition_composer] >= BigInt(COMPOSERS.length))
        throw Error('Invalid composition composer');
    // A refused file is one more than its index in the request.
    if (fields[FIELD.refused_file] > BigInt(Number.MAX_SAFE_INTEGER))
        throw Error('Invalid refused file');
    // A pending reveal's page is one more than its index, and names a page only on a refusal.
    if (
        fields[FIELD.reveal_page] > BigInt(Number.MAX_SAFE_INTEGER) ||
        (fields[FIELD.reveal_page] && !fields[FIELD.status])
    )
        throw Error('Invalid reveal page');
    if (fields[FIELD.score_reserved_4] !== 0n) throw Error('Invalid composition scoring');
    // The object in text a committed command wrote: one more than where its call starts.
    if (
        fields[FIELD.written_object_start] > BigInt(Number.MAX_SAFE_INTEGER) ||
        (fields[FIELD.written_object_start] && !fields[FIELD.committed])
    )
        throw Error('Invalid written object');
    if (fields[FIELD.provisional] > 1n || (fields[FIELD.provisional] && !fields[FIELD.cursor]))
        throw Error('Invalid provisional step');
    if (
        fields[FIELD.repeated] > BigInt(LIMIT.repeats) ||
        (fields[FIELD.repeated] && !fields[FIELD.committed])
    )
        throw Error('Invalid visual repeat count');
    if (fields[FIELD.formats_kept] > 1n || (fields[FIELD.formats_kept] && !fields[FIELD.committed]))
        throw Error('Invalid kept formats');
    // A copy's clipboard ends with its source; a paste's reason names what of its source it is.
    const pasteProblem = Number(fields[FIELD.paste_reason] >> 8n);
    const pasteReason = PASTE_REASONS[Number(fields[FIELD.paste_reason] & 255n)];
    if (
        fields[FIELD.clipboard_source] > BigInt(clipboardLength) ||
        (fields[FIELD.paste_reason] && !pasteReason) ||
        (pasteProblem && (pasteProblem < 3000 || pasteProblem >= 4000)) ||
        fields[FIELD.paste_from] > fields[FIELD.paste_to] ||
        // The request fits its four-byte frame. The session checks the bytes actually sent.
        fields[FIELD.paste_to] > 0xffffffffn ||
        (fields[FIELD.paste_to] && !pasteReason)
    )
        throw Error('Invalid paste');
    const composition = [
        OP.composition_state,
        OP.paragraph_settings,
        OP.style_settings,
        OP.story_settings,
    ].includes(Number(fields[FIELD.operation]))
        ? {
              paragraphs: Number(fields[FIELD.scope_paragraphs]),
              mixed: Number(fields[FIELD.scope_mixed]),
              scopeMixed: Number(fields[FIELD.scope_supplier_mixed]),
              style: Number(fields[FIELD.scope_style]),
              styleMixed: fields[FIELD.scope_style_mixed] === 1n,
              scopes: Array.from({ length: COMPOSITION_FIELDS }, (_, i) =>
                  Number(fields[FIELD.scope_field_0 + i]),
              ),
              language: {
                  present: fields[FIELD.language_present] === 1n,
                  outcome: Number(fields[FIELD.language_outcome]),
                  text: decode(
                      b.subarray(
                          offset + problemCount * RECORD.problem + notesLength,
                          offset + problemCount * RECORD.problem + notesLength + languageLength,
                      ),
                  ),
                  revealable: fields[FIELD.language_revealable] === 1n,
                  from: Number(fields[FIELD.language_from]),
                  to: Number(fields[FIELD.language_to]),
              },
              present: fields[FIELD.composition_present] === 1n,
              optimized: fields[FIELD.composition_optimized] === 1n,
              // Each alignment whose word ends in justify justifies (LANGUAGE §6).
              justify: ALIGNMENTS[Number(fields[FIELD.composition_justify])].endsWith('justify'),
              alignment: Number(fields[FIELD.composition_justify]),
              hyphenation: fields[FIELD.composition_hyphenation] === 1n,
              // Each range's min, desired and max: absolute signed parts, as exact source values.
              wordSpacing: range(fields, 'word_spacing', 'word-spacing'),
              glyphScaling: range(fields, 'glyph_scaling', 'glyph-scaling'),
              letterSpacing: range(fields, 'letter_spacing', 'letter-spacing'),
              protrusion: fields[FIELD.composition_protrusion] === 1n,
              direction: Number(fields[FIELD.composition_direction]),
              composer: COMPOSERS[Number(fields[FIELD.composition_composer])],
              outcome: Number(fields[FIELD.composition_outcome]),
              specified: Number(fields[FIELD.composition_specified]),
              revealable: Number(fields[FIELD.composition_revealable]),
              capabilities: Number(fields[FIELD.composition_capabilities]),
              scoring: Array.from({ length: 2 }, (_, i) =>
                  Number(fields[FIELD.composition_score_0 + i]),
              ),
              // Origins 16 to 19 follow the first sixteen's words elsewhere in the header, and 20
              // past the composer's.
              origins: Array.from({ length: COMPOSITION_FIELDS }, (_, i) => {
                  const from =
                      i < 16
                          ? FIELD.composition_origin_0_from + 2 * i
                          : i < 20
                            ? FIELD.composition_origin_16_from + 2 * (i - 16)
                            : FIELD.composition_origin_20_from + 2 * (i - 20);
                  return { from: Number(fields[from]), to: Number(fields[from + 1]) };
              }),
          }
        : null;
    const usage = {
        packetBytes: Number(fields[FIELD.packet_bytes]),
        svgBytes: Number(fields[FIELD.svg_bytes]),
        totalOverflow: String(fields[FIELD.total_overflow]),
        searchDetails: Object.fromEntries(
            [
                'fitting_index_clusters',
                'fitting_patch_clusters',
                'fitting_queries',
                'fitting_certified',
                'fitting_fallbacks',
                'fitting_byte_visits',
                'fitting_verifications',
                'prepared_boundaries',
                'compact_prefix_fallback_kind',
                'compact_prefix_fallback_spacing',
                'compact_prefix_fallback_bidi',
                'compact_prefix_fallback_join',
                'compact_prefix_fallback_floor_certificate',
                'compact_prefix_fallback_topology',
                'prepared_fallback_start',
                'prepared_fallback_spacing',
                'prepared_fallback_empty',
                'tracking_exact_fallback_edges',
                'bound_prunes',
                'prepared_reuse_edges',
                'compact_prefix_safe_edges',
                'ordinary_discretionary_search_calls',
            ].map((key, i) => [key, Number(fields[FIELD.fitting_index_clusters + i])]),
        ),
        cpuUs: fields.slice(FIELD.cpu_us_0, FIELD.command_cpu_us).map(Number),
        lineDetails: Array.from({ length: lineCount }, (_, i) => {
            const at =
                offset +
                problemCount * RECORD.problem +
                notesLength +
                languageLength +
                i * RECORD.line;
            return {
                line: Number(b.readBigUInt64BE(at)),
                page: Number(b.readBigUInt64BE(at + 8)),
                ...Object.fromEntries(
                    [
                        'body',
                        'target',
                        'logical',
                        'optical',
                        'residual',
                        'origin',
                        'left',
                        'right',
                    ].map((key, j) => [key, String(b.readBigInt64BE(at + 16 + j * 8))]),
                ),
                flags: Number(b.readBigUInt64BE(at + 80)),
            };
        }),
        shaperCalls: Number(fields[FIELD.shaper_calls]),
        outlineCalls: Number(fields[FIELD.outline_calls]),
        providerCalls: Number(fields[FIELD.provider_calls]),
        expansion: Number(fields[FIELD.expanded_fragments]),
        tracking: Number(fields[FIELD.tracked_pairs]),
        optical: Number(fields[FIELD.optical_edges]),
        overfull: Number(fields[FIELD.overfull_lines]),
        candidates: Number(fields[FIELD.automatic_candidates]),
        automaticBreaks: Number(fields[FIELD.automatic_breaks]),
        unavailableLanguages: Number(fields[FIELD.unavailable_languages]),
        lines: Number(fields[FIELD.selected_lines]),
        spaces: Number(fields[FIELD.adjusted_spaces]),
        configured: fields[FIELD.composition_configured] === 1n,
        unavailable: fields[FIELD.composition_unavailable] === 1n,
        optimized: fields[FIELD.optimized] === 1n,
        states: Number(fields[FIELD.optimizer_states]),
        edges: Number(fields[FIELD.optimizer_edges]),
        certified: Number(fields[FIELD.optimizer_certified]),
        exact: Number(fields[FIELD.optimizer_exact]),
    };
    const reply = {
        // Automatic continuation of the reported publication.
        flow: {
            outcome: FLOW_OUTCOMES[flowOutcome],
            failed:
                fields[FIELD.flow_failed] === 0xffffffffffffffffn
                    ? null
                    : Number(fields[FIELD.flow_failed]),
            passes: Number(fields[FIELD.flow_passes]),
            unplaced: Number(fields[FIELD.flow_unplaced]),
        },
        treeRefusal: TREE_REFUSALS[Number(fields[FIELD.tree_refusal])],
        editRefusal: EDIT_REFUSALS[Number(fields[FIELD.edit_refusal])],
        refusedFile: fields[FIELD.refused_file] ? Number(fields[FIELD.refused_file]) - 1 : null,
        writtenObjectStart: fields[FIELD.written_object_start]
            ? Number(fields[FIELD.written_object_start]) - 1
            : null,
        refusalProblem: fields[FIELD.refusal_problem]
            ? Number(fields[FIELD.refusal_problem])
            : null,
        fit: {
            outcome: FIT_OUTCOMES[Number(fields[FIELD.fit_result] % 256n)],
            added: Number((fields[FIELD.fit_result] >> 8n) % 256n),
            probes: Number(fields[FIELD.fit_result] >> 16n),
        },
        preflight,
        proof: proofLength && !proofRefused ? base64Encode(b.subarray(fileStart)) : null,
        proofRefusal,
        pdfxWarnings,
        picturesAsText,
        facts: factsLength ? base64Encode(b.subarray(b.length - factsLength)) : null,
        commandSchema: schemaLength ? decode(b.subarray(b.length - schemaLength)) : null,
        filesGeneration,
        resource: resourceLength
            ? {
                  sha256: b
                      .subarray(b.length - resourceLength, b.length - resourceLength + 32)
                      .toString('hex'),
                  bytes: base64Encode(b.subarray(b.length - resourceLength + 32)),
              }
            : null,
        // An answered text extraction carries its text, however short.
        clipboard:
            fields[FIELD.status] === 0n && carries(FIELD.clipboard_length, op, true)
                ? decode(
                      b.subarray(
                          b.length - clipboardLength,
                          b.length - Number(fields[FIELD.clipboard_source]),
                      ),
                  )
                : null,
        clipboardSource: fields[FIELD.clipboard_source]
            ? decode(b.subarray(b.length - Number(fields[FIELD.clipboard_source])))
            : null,
        paste: pasteReason
            ? {
                  reason: pasteReason,
                  problem: pasteProblem || null,
                  from: Number(fields[FIELD.paste_from]),
                  to: Number(fields[FIELD.paste_to]),
              }
            : null,
        commandCpuUs: Number(fields[FIELD.command_cpu_us]),
        composition,
        usage,
        patch: {
            from: Number(fields[FIELD.patch_from]),
            to: Number(fields[FIELD.patch_to]),
            inserted: Number(fields[FIELD.patch_inserted]),
            visits: Number(fields[FIELD.patch_visits]),
        },
        reveal: fields[FIELD.reveal_epoch]
            ? fields.slice(FIELD.reveal_epoch, FIELD.patch_from).map(String)
            : null,
        // A reveal refused because its place's page is pending: that page, asked for again.
        ...(fields[FIELD.repeated] ? { repeated: Number(fields[FIELD.repeated]) } : {}),
        ...(fields[FIELD.formats_kept] ? { formatsKept: true } : {}),
        revealPage: fields[FIELD.reveal_page] > 0n ? Number(fields[FIELD.reveal_page] - 1n) : null,
        problems,
        snapshot: String(fields[FIELD.snapshot]),
        saved: fields[FIELD.saved] === 1n,
        exported: fields[FIELD.exported] === 1n,
        savedRevision: String(fields[FIELD.saved_revision]),
        exportedRevision: String(fields[FIELD.exported_revision]),
        checkpointBytes: Number(fields[FIELD.checkpoint_bytes]),
        document: String(fields[FIELD.document]),
        sequence: String(fields[FIELD.sequence]),
        revision: String(fields[FIELD.revision]),
        status: Number(fields[FIELD.status]),
        committed: fields[FIELD.committed] === 1n,
        derivedStatus: Number(fields[FIELD.derived_status]),
        content: String(fields[FIELD.content]),
        cursor: Number(fields[FIELD.cursor]),
        steps: Number(fields[FIELD.steps]),
        truncated: Number(fields[FIELD.truncated]),
        provisional: fields[FIELD.provisional] === 1n,
        highWater: String(fields[FIELD.high_water]),
        units: Number(fields[FIELD.units]),
        eol: ['LF', 'CRLF', 'CR'][Number(fields[FIELD.eol])],
        bom: fields[FIELD.bom] === 1n,
        get source() {
            return encodedSource(this[SOURCE_PIECES].bytes);
        },
        // Joined when read: a reply sent as a source delta never reads it.
        get projection() {
            return this[SOURCE_PIECES].projection.whole();
        },
        // Each atom of the projection (EDITOR_APP "Source projection"): a unit shown as U+FFFD, the
        // first of its exact bytes and how many, three numbers each.
        get atoms() {
            return this[SOURCE_PIECES].atoms;
        },
        [SOURCE_PIECES]: { bytes, projection: text, atoms },
        [SOURCE_CHANGE]: change,
        publishing: publishingLength
            ? decodePublishing(
                  b.subarray(
                      b.length - publishingLength - clipboardLength,
                      b.length - clipboardLength,
                  ),
                  bytes.length,
              )
            : null,
        html: sections ? '' : decode(paint),
        sections: sections && paint.length ? paint : null,
        phase: Number(fields[FIELD.phase]),
        renderStatus: Number(fields[FIELD.render_status]),
        attempt: String(fields[FIELD.attempt]),
        publication: String(fields[FIELD.publication]),
        generation: String(fields[FIELD.generation]),
        originStart: String(fields[FIELD.origin_start]),
        originLength: String(fields[FIELD.origin_length]),
        trusted: fields[FIELD.trusted] === 1n,
        authorized: fields[FIELD.trusted] !== 0n,
        ackRevision: String(fields[FIELD.ack_revision]),
        ackContent: String(fields[FIELD.ack_content]),
        replayed: fields[FIELD.replayed] === 1n,
        liveBytes: String(fields[FIELD.live_bytes]),
        peakBytes: String(fields[FIELD.peak_bytes]),
        diagnostic: decode(message),
        documentOutcome: Number(fields[FIELD.document_outcome]),
        format: {
            state: Number(fields[FIELD.format_state]),
            on: (fields[FIELD.format_flags] & 1n) !== 0n,
            off: (fields[FIELD.format_flags] & 2n) !== 0n,
            reason: Number(fields[FIELD.format_reason]),
        },
        postSelection:
            fields[FIELD.has_selection] === 1n
                ? {
                      from: Number(fields[FIELD.selection_from]),
                      to: Number(fields[FIELD.selection_to]),
                      ...(fields[FIELD.history_object] === 1n ? { object: true } : {}),
                  }
                : null,
    };
    return reply;
}

/** The changes, then the Source pane's caret before and after them when given: the anchor and the
 * head of each. */
export function encodeChanges(changes, places) {
    if (!Array.isArray(changes)) throw Error('Invalid source change batch');
    let length = 0;
    const chunks = [];
    for (const change of changes) {
        if (
            !Number.isSafeInteger(change.from) ||
            change.from < 0 ||
            !Number.isSafeInteger(change.to) ||
            change.to < change.from ||
            typeof change.text !== 'string' ||
            !change.text.isWellFormed()
        )
            throw Error('Invalid source change');
        const bytes = Buffer.from(change.text, 'utf8'),
            head = Buffer.alloc(24);
        [change.from, change.to, bytes.length].forEach((v, i) =>
            head.writeBigUInt64BE(BigInt(v), i * 8),
        );
        length += 24 + bytes.length;
        chunks.push(head, bytes);
    }
    if (places) {
        const ends = [places.before, places.after].flatMap((at) => [at?.anchor, at?.head]);
        if (!ends.every((v) => Number.isSafeInteger(v) && v >= 0))
            throw Error('Invalid source caret');
        const tail = Buffer.alloc(32);
        ends.forEach((v, i) => tail.writeBigUInt64BE(BigInt(v), i * 8));
        length += 32;
        chunks.push(tail);
    }
    return Buffer.concat(chunks, length);
}
