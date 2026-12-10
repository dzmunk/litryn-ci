import { decodePublishing } from './publishing.mjs';
import { Buffer } from 'buffer';
import { compositionPartValue } from './composition_values.mjs';
// litryn_live_edit_refusal, in value order.
const EDIT_REFUSALS = [null, 'cell-boundary'];
// litryn_publishing_tree_refusal, in value order.
const TREE_REFUSALS = [
    null,
    'unknown',
    'derived',
    'not-group',
    'cross-owner',
    'cycle',
    'not-siblings',
    'noncontiguous',
    'ancestor',
    'duplicate',
    'depth',
    'referenced',
    'name-invalid',
    'name-taken',
    'comment',
    'geometry',
    'empty',
    'stale',
    'effect',
    'coordinates',
    'shared-clip',
    'not-shared',
    'relationship',
    'value-invalid',
    'no-fit',
    'included',
    'not-copyable',
    'decoration-order',
    'layered',
];
// litryn_frame_fit_outcome, in value order.
const FIT_OUTCOMES = [
    'ready',
    'unchanged',
    'no-frame',
    'generated',
    'no-text',
    'no-room',
    'page-bound',
    'page-ceiling',
    'composition',
    'unauthorized',
    'source',
    'work',
    'stale',
    'effect',
    'coordinates',
    'shared-clip',
    'not-shared',
];
import {
    FIELD,
    RESPONSE_WORDS,
    RESPONSE_HEADER as HEADER,
    LIMIT,
    RECORD,
    OP,
    COMPOSITION_FIELD,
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
const jsonQuery = (op) =>
    op === OP.command_schema || op === OP.outline || op === OP.explain || op === OP.library_state;
export function decodeResponse(b, { protocol, op, sections = false }) {
    if (b.length < HEADER) throw Error('Truncated worker header');
    const fields = Array.from({ length: RESPONSE_WORDS }, (_, i) => b.readBigUInt64BE(i * 8));
    const source = Number(fields[FIELD.source_length]),
        projection = Number(fields[FIELD.projection_length]),
        html = Number(fields[FIELD.paint_length]),
        diagnostic = Number(fields[FIELD.diagnostic_length]),
        problemCount = Number(fields[FIELD.problem_count]),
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
    const proofOperation = op === OP.proof_pdf || op === OP.proof_svg || op === OP.proof_pdfx;
    if (
        fields[FIELD.version] !== BigInt(protocol) ||
        fields[FIELD.operation] !== BigInt(op) ||
        flowOutcome > 3 ||
        fields[FIELD.flow_unplaced] > 4096n ||
        fields[FIELD.fit_result] >= 1n << 24n ||
        fields[FIELD.fit_result] % 256n > 13n ||
        source > Number.MAX_SAFE_INTEGER ||
        projection > Number.MAX_SAFE_INTEGER ||
        html > Number.MAX_SAFE_INTEGER ||
        publishingLength > Number.MAX_SAFE_INTEGER - html ||
        clipboardLength > Number.MAX_SAFE_INTEGER ||
        filesGeneration > Number.MAX_SAFE_INTEGER ||
        factsLength >
            Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength - resourceLength ||
        (factsLength &&
            (op !== OP.layout_facts || fields[FIELD.status] !== 0n || factsLength < 56)) ||
        (op === OP.layout_facts && fields[FIELD.status] === 0n && !factsLength) ||
        schemaLength >
            Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength - resourceLength ||
        (schemaLength && (!jsonQuery(op) || fields[FIELD.status] !== 0n)) ||
        (jsonQuery(op) && fields[FIELD.status] === 0n && !schemaLength) ||
        resourceLength > Number.MAX_SAFE_INTEGER - html - publishingLength - clipboardLength ||
        (resourceLength &&
            (op !== OP.library_get || fields[FIELD.status] !== 0n || resourceLength <= 32)) ||
        clipboardLength > Number.MAX_SAFE_INTEGER - html - publishingLength ||
        (clipboardLength && (op !== OP.extract_text || fields[FIELD.status] !== 0n)) ||
        (op === OP.publishing_state && fields[FIELD.status] === 0n && !publishingLength) ||
        (publishingLength && (op !== OP.publishing_state || fields[FIELD.status] !== 0n)) ||
        preflightLength >
            Number.MAX_SAFE_INTEGER -
                html -
                publishingLength -
                clipboardLength -
                resourceLength -
                factsLength ||
        (preflightLength &&
            (op !== OP.preflight || fields[FIELD.status] !== 0n || preflightLength < 32)) ||
        (op === OP.preflight && fields[FIELD.status] === 0n && !preflightLength) ||
        proofLength >
            Number.MAX_SAFE_INTEGER -
                html -
                publishingLength -
                clipboardLength -
                resourceLength -
                factsLength -
                preflightLength ||
        (proofLength && (!proofOperation || fields[FIELD.status] !== 0n || proofLength < 8)) ||
        (proofOperation && fields[FIELD.status] === 0n && !proofLength) ||
        diagnostic > LIMIT.diagnostic ||
        problemCount > LIMIT.problems ||
        languageLength > LIMIT.language ||
        lineCount > LIMIT.lines ||
        HEADER +
            source +
            projection +
            html +
            diagnostic +
            problemCount * 24 +
            languageLength +
            lineCount * 88 +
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
            flags.some((value) => value > 15n) ||
            flags.filter((value) => value !== 0n).length !== blocked
        )
            throw Error('Invalid native preflight flags');
        preflight = { pages, blocked, flags: flags.map(Number) };
    }
    // PDF/X-4 (protocol 128) answers with its file or its refusal: "LTXR1", then for each reason
    // its problem code and its place (UTF-16 from and to, 2^64 - 1 for none), 8 bytes each. A file
    // written with warnings follows them: "LTXW1", their number, then for each its code, its place
    // and the ICC profile's version as its header writes it.
    const proofStart = b.length - proofLength;
    const proofHead = proofLength ? b.subarray(proofStart, proofStart + 8) : null;
    const pdfxRefused =
        op === OP.proof_pdfx &&
        !!proofHead?.equals(Buffer.from('LTXR1\0\0\0', 'latin1')) &&
        (proofLength - 8) % 24 === 0;
    let pdfxWarnings = null,
        fileStart = proofStart;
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
    const fileHead = proofLength ? b.subarray(fileStart, fileStart + 8) : null;
    if (
        fileHead &&
        !pdfxRefused &&
        !fileHead.equals(
            Buffer.from(
                op === OP.proof_pdf ? '%PDF-1.7' : op === OP.proof_pdfx ? '%PDF-1.6' : '<svg xml',
            ),
        )
    )
        throw Error('Invalid native proof format');
    let pdfxRefusal = null;
    if (pdfxRefused) {
        const data = b.subarray(b.length - proofLength + 8);
        pdfxRefusal = Array.from({ length: data.length / 24 }, (_, i) => {
            const code = data.readBigUInt64BE(i * 24),
                from = data.readBigUInt64BE(i * 24 + 8),
                to = data.readBigUInt64BE(i * 24 + 16);
            const placed = from !== 0xffffffffffffffffn;
            if (
                code < 3225n ||
                code > 3234n ||
                placed !== (to !== 0xffffffffffffffffn) ||
                (placed && (to < from || to > BigInt(Number.MAX_SAFE_INTEGER)))
            )
                throw Error('Invalid PDF/X-4 refusal');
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
    const raw = b.subarray(offset, (offset += source)),
        projected = b.subarray(offset, (offset += projection)),
        paint = b.subarray(offset, (offset += html)),
        message = b.subarray(offset, (offset += diagnostic)),
        problems = Array.from({ length: problemCount }, (_, i) => ({
            code: Number(b.readBigUInt64BE(offset + i * 24)),
            from: Number(b.readBigUInt64BE(offset + i * 24 + 8)),
            to: Number(b.readBigUInt64BE(offset + i * 24 + 16)),
        }));
    const decode = (value) => {
        try {
            return new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(value);
        } catch {
            throw Error('Invalid UTF-8 in native text field');
        }
    };
    const scoped = op === OP.paragraph_settings || op === OP.style_settings;
    for (let i = FIELD.scope_paragraphs; i <= FIELD.scope_reserved_4; i++) {
        const v = fields[i];
        if (
            (!scoped && v !== 0n) ||
            (i >= FIELD.scope_reserved_0 && v !== 0n) ||
            (i >= FIELD.scope_field_0 && v > 4n) ||
            (i === FIELD.scope_style && v > 128n) ||
            (i === FIELD.scope_style_mixed && v > 1n) ||
            ((i === FIELD.scope_mixed || i === FIELD.scope_supplier_mixed) &&
                v >= 1n << BigInt(COMPOSITION_FIELDS))
        )
            throw Error('Invalid composition scope');
    }
    if (fields[FIELD.tree_refusal] >= BigInt(TREE_REFUSALS.length))
        throw Error('Invalid tree refusal');
    // Only a refused command names why a visual edit was refused (protocol 95).
    if (
        fields[FIELD.edit_refusal] >= BigInt(EDIT_REFUSALS.length) ||
        (fields[FIELD.edit_refusal] && fields[FIELD.status] === 0n)
    )
        throw Error('Invalid edit refusal');
    for (let i = FIELD.composition_reserved_1; i < FIELD.tree_refusal; i++)
        if (fields[i] !== 0n) throw Error('Invalid composition origin');
    // Only a refused image tool's file, supply or Open with files names its problem (protocol
    // 120): an image problem code of G10's block.
    if (
        fields[FIELD.image_refusal] &&
        (fields[FIELD.status] === 0n ||
            fields[FIELD.image_refusal] < 3000n ||
            fields[FIELD.image_refusal] >= 4000n ||
            ![OP.image_edit, OP.open_with_files, OP.library_supply].includes(op))
    )
        throw Error('Invalid image refusal');
    if (fields[FIELD.composition_reserved_0] !== 0n) throw Error('Invalid composition range');
    // Only a refused Open with files names a file: one more than its index in the request.
    if (
        fields[FIELD.refused_file] > BigInt(Number.MAX_SAFE_INTEGER) ||
        (fields[FIELD.refused_file] && (op !== OP.open_with_files || fields[FIELD.status] === 0n))
    )
        throw Error('Invalid refused file');
    for (let i = FIELD.score_reserved_0; i <= FIELD.score_reserved_5; i++)
        if (fields[i] !== 0n) throw Error('Invalid composition scoring');
    const composition = [OP.composition_state, OP.paragraph_settings, OP.style_settings].includes(
        Number(fields[FIELD.operation]),
    )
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
                          offset + problemCount * 24,
                          offset + problemCount * 24 + languageLength,
                      ),
                  ),
                  revealable: fields[FIELD.language_revealable] === 1n,
                  from: Number(fields[FIELD.language_from]),
                  to: Number(fields[FIELD.language_to]),
              },
              present: fields[FIELD.composition_present] === 1n,
              objective: Number(fields[FIELD.composition_objective]),
              optimized: fields[FIELD.composition_optimized] === 1n,
              justify: fields[FIELD.composition_justify] === 1n,
              alignment: Number(fields[FIELD.composition_justify]),
              hyphenation: fields[FIELD.composition_hyphenation] === 1n,
              // Each range's min, desired and max: absolute signed parts, as exact source values.
              wordSpacing: range(fields, 'word_spacing', 'word-spacing'),
              glyphScaling: range(fields, 'glyph_scaling', 'glyph-scaling'),
              letterSpacing: range(fields, 'letter_spacing', 'letter-spacing'),
              protrusion: fields[FIELD.composition_protrusion] === 1n,
              outcome: Number(fields[FIELD.composition_outcome]),
              specified: Number(fields[FIELD.composition_specified]),
              revealable: Number(fields[FIELD.composition_revealable]),
              capabilities: Number(fields[FIELD.composition_capabilities]),
              scoring: Array.from({ length: 2 }, (_, i) =>
                  Number(fields[FIELD.composition_score_0 + i]),
              ),
              // Origins 16 and later follow the first sixteen's words elsewhere in the header.
              origins: Array.from({ length: COMPOSITION_FIELDS }, (_, i) => {
                  const from =
                      i < 16
                          ? FIELD.composition_origin_0_from + 2 * i
                          : FIELD.composition_origin_16_from + 2 * (i - 16);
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
            const at = offset + problemCount * 24 + languageLength + i * 88;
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
        exhausted: Number(fields[FIELD.search_exhausted]),
        searchUsed: fields.slice(FIELD.search_used_0, FIELD.language_present).map(Number),
    };
    const reply = {
        // Automatic continuation of the reported publication.
        flow: {
            outcome: ['ready', 'unplaceable', 'limit', 'search'][flowOutcome],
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
        imageRefusal: fields[FIELD.image_refusal] ? Number(fields[FIELD.image_refusal]) : null,
        fit: {
            outcome: FIT_OUTCOMES[Number(fields[FIELD.fit_result] % 256n)],
            added: Number((fields[FIELD.fit_result] >> 8n) % 256n),
            probes: Number(fields[FIELD.fit_result] >> 16n),
        },
        preflight,
        proof: proofLength && !pdfxRefused ? b.subarray(fileStart).toString('base64') : null,
        pdfxRefusal,
        pdfxWarnings,
        facts: factsLength ? b.subarray(b.length - factsLength).toString('base64') : null,
        commandSchema: schemaLength ? decode(b.subarray(b.length - schemaLength)) : null,
        filesGeneration,
        resource: resourceLength
            ? {
                  sha256: b
                      .subarray(b.length - resourceLength, b.length - resourceLength + 32)
                      .toString('hex'),
                  bytes: b.subarray(b.length - resourceLength + 32).toString('base64'),
              }
            : null,
        clipboard:
            op === OP.extract_text && fields[FIELD.status] === 0n
                ? decode(b.subarray(b.length - clipboardLength))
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
        highWater: String(fields[FIELD.high_water]),
        units: Number(fields[FIELD.units]),
        eol: ['LF', 'CRLF', 'CR'][Number(fields[FIELD.eol])],
        bom: fields[FIELD.bom] === 1n,
        source: raw.toString('base64'),
        projection: decode(projected),
        publishing: publishingLength
            ? decodePublishing(
                  b.subarray(
                      b.length - publishingLength - clipboardLength,
                      b.length - clipboardLength,
                  ),
                  source,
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
                  }
                : null,
    };
    return reply;
}

export function encodeChanges(changes) {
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
    return Buffer.concat(chunks, length);
}
