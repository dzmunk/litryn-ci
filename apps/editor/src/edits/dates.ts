// Insert › Date… (LANGUAGE "\today"): the formats offered, each shown as it prints today in the
// text's language, and the source each writes: the date as plain text, or `\today` with its
// format, which prints the date the document is opened on.
// Explicit extension: the tests load this module in Node directly.
import { atomSource, checkRange } from './vocabulary_source.ts';

/** A day: its year, month (1 to 12) and day of the month. */
interface Day {
    year: number;
    month: number;
    day: number;
}

/** The formats offered: the language's long date (null), its month and year, and ISO 8601. */
export const DATE_FORMATS: readonly (string | null)[] = [
    null,
    '{month} {year}',
    '{year}-{month:nn}-{day:nn}',
];

const OPTIONS = { timeZone: 'UTC', calendar: 'gregory', numberingSystem: 'latn' } as const;

/** The Intl locale of a text's language tag, or null when the browser holds none for it. */
function locale(language: string) {
    try {
        return Intl.DateTimeFormat.supportedLocalesOf([language]).length ? language : null;
    } catch {
        return null;
    }
}

/**
 * `day` as \today writes it in `language` by `format` (null: the language's long date), the month
 * named as a date with its day names it where the format holds a day, and alone otherwise; in a
 * language with no names, "YYYY-MM-DD" and the month's number, as the engine does. The names are
 * the browser's copy of the Unicode CLDR data, which the release's are made from.
 */
export function dateText(day: Day, language: string, format: string | null) {
    const at = new Date(Date.UTC(day.year, day.month - 1, day.day));
    const tag = locale(language);
    const long = tag
        ? new Intl.DateTimeFormat(tag, {
              ...OPTIONS,
              year: 'numeric',
              month: 'long',
              day: 'numeric',
          })
        : null;
    if (format === null) {
        if (long) return long.format(at);
        format = '{year}-{month:nn}-{day:nn}';
    }
    const withDay = /\{day(:nn)?\}/.test(format);
    const month = !tag
        ? String(day.month)
        : withDay
          ? long!.formatToParts(at).find((p) => p.type === 'month')!.value
          : new Intl.DateTimeFormat(tag, { ...OPTIONS, month: 'long' }).format(at);
    const two = (n: number) => String(n).padStart(2, '0');
    const parts: Record<string, string> = {
        day: String(day.day),
        'day:nn': two(day.day),
        month,
        'month:nn': two(day.month),
        year: String(day.year),
    };
    return format.replace(/\{\{|\}\}|\{([a-z:]+)\}/g, (whole, name: string | undefined) =>
        name === undefined ? whole[0]! : (parts[name] ?? whole),
    );
}

/** Today where the editor runs, as the engine reads it at Open. */
export function today(): Day {
    const now = new Date();
    return { year: now.getFullYear(), month: now.getMonth() + 1, day: now.getDate() };
}

/**
 * The edit Insert › Date… makes at the caret `from`..`to`: the date as text, or, when it is to
 * update, `\today` with its format (none for the long date), which prints the date the document
 * is opened on. The caret goes after it.
 */
export function dateChanges(
    source: string,
    from: number,
    to: number,
    format: string | null,
    text: string,
    update: boolean,
) {
    checkRange(source, from, to);
    const quoted = format?.replace(/\\/g, '\\\\').replace(/"/g, '\\"');
    const insert = !update
        ? text.replace(/[\\{}]/g, '\\$&')
        : format === null
          ? atomSource('today', source, to)
          : `\\today(format: "${quoted}")`;
    return { changes: [{ from, to, insert }], caret: from + insert.length };
}
