// What each reply of the host holds (EDITOR_APP "Replies"). The lease's reply is the session's
// whole state: besides what a command's reply carries, it holds what is fixed for the host's life,
// the release's policies and the project profile or why there is none (`HostFixed`). A query's
// reply, its answer, names the document and revision it describes and holds its own fields alone,
// checked here before any reader takes it; one for another document or revision is the reader's to
// drop, as one is today.
import {
    type CompositionState,
    type CountedReading,
    type FormatInfo,
    type ParagraphKinds,
    type ParagraphScope,
    type PublishingState,
    type RefusedText,
    type SelectedText,
    type Snapshot,
    type WrittenOption,
    base64Text,
    decimalIdentity,
} from './protocol.ts';

/** What the lease's reply holds that no other does, fixed for the host's life. */
export type HostFixed = {
    policies: unknown;
    projectProfile: string | null;
    /** Why the host has no project profile, as it words it: any length. */
    projectError: string;
};

/** The fixed part of the lease's reply, checked. */
export function hostFixed(reply: Snapshot): HostFixed {
    const item = reply as Snapshot & Record<string, unknown>;
    const { policies, projectProfile, projectError } = item;
    if (!policies || typeof policies !== 'object') throw Error('Invalid release policies');
    if (
        projectProfile !== null &&
        (typeof projectProfile !== 'string' || !base64Text(projectProfile))
    )
        throw Error('Invalid project snapshot bytes: projectProfile');
    if (typeof projectError !== 'string') throw Error('Invalid project availability diagnostic');
    return { policies, projectProfile, projectError };
}

/** What every answer names. */
export type Described = { document: string; revision: string };
/** An answer the worker gave: its status too, 0 when answered. */
type Answered = Described & { status: number };
/** One wrapper's state as a format-state question answers it, in the order its wrappers were
 * asked, with the worker's status for that wrapper. */
type FormatAnswer = FormatInfo & { status: number };
type Composed = Answered & { composition: CompositionState | null };
// Why PDF/X-4 export refused: each reason's problem code (3225 to 3233) and its place in the
// source as UTF-16 offsets, null where it has none (OUTPUT "PDF/X-4").
type ProofRefusal = { code: number; from: number | null; to: number | null }[];
// What PDF/X-4 export wrote with a warning (4020, an ICC profile of version 4.3 or 4.4): each one's
// place, as a refusal's, and the profile's ICC version, "4.3" or "4.4".
type PdfxWarnings = { code: number; from: number | null; to: number | null; version: string }[];
type Preflight = { pages: number; blocked: number; flags: number[] };
/** A preflight's or a proof's answer. */
export type Proofed = Answered & {
    preflight: Preflight | null;
    proof: string | null;
    proofRefusal: ProofRefusal | null;
    pdfxWarnings: PdfxWarnings | null;
    // Reflowable output: how many pictures it holds as their alternative text only.
    picturesAsText: number | null;
    proofPublication: string;
};

/** Each query's answer by its route. */
export interface Answers {
    'format-state': Described & { formats: FormatAnswer[] };
    reveal: Answered & {
        reveal: string[] | null;
        postSelection: Snapshot['postSelection'];
        /** A reveal refused because its place stands on a page left pending: that page, which a
         * render asking for it makes exact (PUBLISHING "Pending pages"). */
        revealPage?: number;
    };
    'composition-state': Composed;
    'style-settings': Composed;
    'story-settings': Composed;
    'paragraph-settings': Composed & {
        /** The page's target a source selection maps to (null for none). */
        reveal: string[] | null;
        /** The written scopes round the one paragraph. */
        scopes?: readonly ParagraphScope[];
        /** How many of them, from the nearest on, its start and end indents may be written on, one
         * more where the text's style may give them. */
        indents?: number;
        /** The options the list round the paragraph writes itself, each as written (null when no
         * UTF-8 text); null when it stands in no list. */
        list?: readonly WrittenOption[] | null;
        /** What kinds the paragraphs are, and which one of them at least can be made. */
        kinds?: ParagraphKinds;
        /** The address or the id of the link written round the caret or the words selected, null
         * when they stand in none; and of the table they stand in, null in none, whether it has
         * header rows, whether it stands whole in a column that holds it, and by how many degrees
         * the cells are turned, null where they differ. */
        link?: string | null;
        table?: { header: boolean; whole: boolean; turn: number | null } | null;
        /** The numbered element round the paragraph, null when it stands in none. */
        counted?: CountedReading | null;
        /** What the paragraphs resolve to alike, by option name, each spelled as Properties shows it
         * (`"font-size": "12pt"`), and the names of those they differ in. */
        effective?: Readonly<Record<string, string>>;
        differ?: readonly string[];
        /** The text properties of the words selected, or of text typed at the caret; null where
         * there is none. */
        text?: SelectedText | RefusedText | null;
        /** A single paragraph's resolved fill or stroke, including its style and any edge. */
        boxPainted?: boolean;
        /** The settings of the story the selection stands in, when the question named it, with
         * their own status: a story refused leaves the paragraph answered. */
        story?: { status: number; composition: CompositionState | null };
    };
    /** The graph; of one read again only what changed, `same` naming the tables that did not since
     * the read the question held. `read` names this one. */
    'publishing-state': Answered & {
        publishing: PublishingState | null;
        same?: readonly string[];
        read?: string;
    };
    'layout-facts': Answered & { facts: string | null; factsPublication: string };
    explain: Answered & { explanation: string | null };
    /** The value each field named gives, as a fixed value writes it, with the expression's UTF-16
     * range in the source; null where none. */
    'value-given': Answered & {
        given?: readonly (readonly [value: string, from: number, to: number] | null)[];
    };
    /** The publication read and each counted match's [index, page left pending or -1, target,
     * anchor, focus] (-1 stops where its page is pending or it is overset). */
    find: Answered & { found?: { publication: string; found: readonly (readonly number[])[] } };
    /** The objects written in text, as JSON (EDITOR_APP "Objects in text"). */
    'text-objects': Answered & { objects: string | null };
    outline: Answered & { outline: string | null };
    /** A selection's text, and the source a copy carries beside it (EDITING "Copied source"). */
    'extract-text': Answered & { clipboard: string | null; clipboardSource: string | null };
    /** The result of a method of the Language Server Protocol, as JSON. */
    language: Answered & { answered: string | null };
    'library-state': Described & { dependencies: string };
    'library-read': Described & { resource: { sha256: string; bytes: string } };
    // Changes whenever the project's files do; recovery reads them again then.
    'recovery-files': Described & {
        /** The generation of the session's files they are (EDITOR_APP "Local recovery"). */
        filesGeneration: number;
        recoveryFiles: { path: string; bytes: string }[];
    };
    // A written project's warnings: 4065 at each carried font file licensed for preview and
    // print only, with its family where the file names one.
    'project-snapshot': Described & {
        /** The checkpoint it was captured at. */
        snapshot: string;
        project: string;
        projectWarnings: { code: number; path: string; family: string | null }[];
    };
    preflight: Proofed;
    'proof-export': Proofed;
}
export type AskedRoute = keyof Answers;

/** The queries the worker answers, with a status. */
const WORKER_ANSWERS: ReadonlySet<AskedRoute> = new Set<AskedRoute>([
    'reveal',
    'composition-state',
    'style-settings',
    'story-settings',
    'paragraph-settings',
    'publishing-state',
    'layout-facts',
    'explain',
    'value-given',
    'find',
    'text-objects',
    'outline',
    'extract-text',
    'language',
    'preflight',
    'proof-export',
]);
const text = (value: unknown) => typeof value === 'string' && value.isWellFormed();
const textOrNull = (value: unknown) => value === null || text(value);
const count = (value: unknown) => Number.isSafeInteger(value) && (value as number) >= 0;

/** A check of an answer's own fields: the first one malformed, or null. */
type Check = (item: Record<string, unknown>) => string | null;
/** A field holding text or null. */
const textField =
    (field: string): Check =>
    (item) =>
        textOrNull(item[field]) ? null : field;
/** A page's target or null. */
const target = (value: unknown) =>
    value === null || (Array.isArray(value) && value.every(decimalIdentity));
const composed: Check = (item) =>
    item.composition === null || typeof item.composition === 'object' ? null : 'composition';
/** A paragraph's answer's story part: none, or a status with a composition or null. */
const storyPart = (value: unknown) => {
    const part = value as Record<string, unknown> | null | undefined;
    return part === undefined || (!!part && count(part.status) && composed(part) === null);
};

const formats: Check = (item) =>
    Array.isArray(item.formats) &&
    item.formats.length > 0 &&
    item.formats.every(
        (f: Record<string, unknown> | null) =>
            !!f &&
            count(f.status) &&
            count(f.state) &&
            count(f.reason) &&
            typeof f.on === 'boolean' &&
            typeof f.off === 'boolean',
    )
        ? null
        : 'formats';
const reveal: Check = (item) => {
    const s = item.postSelection as Record<string, unknown> | null;
    if (!target(item.reveal)) return 'reveal';
    if (s !== null && !(s && count(s.from) && count(s.to))) return 'postSelection';
    return item.revealPage === undefined || count(item.revealPage) ? null : 'revealPage';
};
const facts: Check = (item) => {
    if (!decimalIdentity(item.factsPublication)) return 'factsPublication';
    return item.facts === null || (typeof item.facts === 'string' && base64Text(item.facts))
        ? null
        : 'facts';
};
const found: Check = (item) => {
    const f = item.found as Record<string, unknown> | null | undefined;
    return f === undefined || (decimalIdentity(f?.publication) && Array.isArray(f?.found))
        ? null
        : 'found';
};
const resource: Check = (item) => {
    const r = item.resource as Record<string, unknown> | null;
    return r && typeof r.sha256 === 'string' && typeof r.bytes === 'string' && base64Text(r.bytes)
        ? null
        : 'resource';
};
const project: Check = (item) => {
    if (!decimalIdentity(item.snapshot)) return 'snapshot';
    // A project has no ceiling (DEVELOPMENT "No artificial limits"), as the host's PROJECT_LIMIT
    // says: a print TIFF alone is often larger than the former 8 MiB.
    if (typeof item.project !== 'string' || !base64Text(item.project)) return 'project';
    return Array.isArray(item.projectWarnings) ? null : 'projectWarnings';
};

/** The checks an answer's own fields pass, by route. */
const CHECKS: Record<AskedRoute, Check> = {
    'format-state': formats,
    reveal,
    'composition-state': composed,
    'style-settings': composed,
    'story-settings': composed,
    'paragraph-settings': (item) =>
        !target(item.reveal) ? 'reveal' : storyPart(item.story) ? composed(item) : 'story',
    'publishing-state': (item) =>
        typeof item.publishing !== 'object'
            ? 'publishing'
            : item.same !== undefined && !Array.isArray(item.same)
              ? 'same'
              : null,
    'layout-facts': facts,
    explain: textField('explanation'),
    'value-given': (item) =>
        item.given === undefined || Array.isArray(item.given) ? null : 'given',
    find: found,
    'text-objects': textField('objects'),
    outline: textField('outline'),
    'extract-text': (item) =>
        textOrNull(item.clipboard) ? textField('clipboardSource')(item) : 'clipboard',
    language: textField('answered'),
    'library-state': (item) => (text(item.dependencies) ? null : 'dependencies'),
    'library-read': resource,
    'recovery-files': (item) => {
        if (!count(item.filesGeneration)) return 'filesGeneration';
        return recoveryFiles(item.recoveryFiles) ? null : 'recoveryFiles';
    },
    'project-snapshot': project,
    preflight: (item) => proofed(item),
    'proof-export': (item) => proofed(item),
};

/** Each recovered file at a path of its own, with bytes. */
function recoveryFiles(files: unknown) {
    if (!Array.isArray(files)) return false;
    const paths = new Set<string>();
    for (const entry of files) {
        if (
            !entry ||
            typeof entry.path !== 'string' ||
            !entry.path.length ||
            paths.has(entry.path) ||
            typeof entry.bytes !== 'string' ||
            !entry.bytes.length ||
            !base64Text(entry.bytes)
        )
            return false;
        paths.add(entry.path);
    }
    return true;
}

/** A preflight's or a proof's fields: what fails, or null. */
function proofed(item: Record<string, unknown>) {
    if (!decimalIdentity(item.proofPublication)) return 'proofPublication';
    const report = item.preflight as Preflight | null;
    if (
        report !== null &&
        (!report ||
            !Number.isInteger(report.pages) ||
            report.pages < 0 ||
            !Array.isArray(report.flags) ||
            report.flags.some((flag) => !Number.isInteger(flag) || flag < 0 || flag > 15) ||
            report.blocked !== report.flags.filter((flag) => flag !== 0).length ||
            item.status !== 0)
    )
        return 'preflight';
    const proof = item.proof;
    if (
        proof !== null &&
        (typeof proof !== 'string' || proof.length < 12 || !base64Text(proof) || item.status !== 0)
    )
        return 'proof';
    return item.picturesAsText === null || count(item.picturesAsText) ? null : 'picturesAsText';
}

/** The answer of the query `route`, checked. */
export function parseAnswer<R extends AskedRoute>(route: R, value: unknown): Answers[R] {
    if (!value || typeof value !== 'object') throw Error(`Malformed answer: ${route}`);
    const item = value as Record<string, unknown>;
    for (const key of ['document', 'revision'] as const)
        if (!decimalIdentity(item[key])) throw Error(`Invalid answer identity: ${route} ${key}`);
    if (WORKER_ANSWERS.has(route) && !count(item.status))
        throw Error(`Invalid answer status: ${route}`);
    const failed = CHECKS[route](item);
    if (failed) throw Error(`Invalid answer: ${route} ${failed}`);
    return value as Answers[R];
}
