// File → New choices: ordinary bundled source files, copied once. A created document
// holds only their bytes and the files their images name; nothing here is consulted again.
// Their names and descriptions are examples/starters/starters.json, which `litryn new` lists
// too; the blank one there is the document Create document makes.
import catalogue from '../../../../../examples/starters/starters.json';
import report from '../../../../../examples/starters/report.litryn';
import fixedPage from '../../../../../examples/starters/fixed-page.litryn';
import editorial from '../../../../../examples/starters/editorial.litryn';
import book from '../../../../../examples/starters/book.litryn';
import river from '../../../../../examples/resources/river.png';

export interface Starter {
    id: string;
    name: string;
    filename: string;
    description: string;
    source: string;
    assets?: { path: string; bytes: string }[];
}

const files: Record<string, Pick<Starter, 'source' | 'assets'>> = {
    report: { source: report },
    'fixed-page': { source: fixedPage },
    editorial: { source: editorial, assets: [{ path: 'images/river.png', bytes: river }] },
    book: { source: book },
};

export const starters: Starter[] = catalogue
    .filter((starter) => starter.id in files)
    .map((starter) => ({
        ...starter,
        filename: `${starter.name}.litryn`,
        ...files[starter.id]!,
    }));
