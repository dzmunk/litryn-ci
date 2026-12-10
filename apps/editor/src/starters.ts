// File → New choices: ordinary bundled source files, copied once. A created document
// holds only their bytes and the files their images name; nothing here is consulted again.
import report from '../../../examples/starters/report.litryn';
import fixedPage from '../../../examples/starters/fixed-page.litryn';
import editorial from '../../../examples/starters/editorial.litryn';
import river from '../../../examples/resources/river.png';

export const starters: {
    id: string;
    name: string;
    filename: string;
    description: string;
    source: string;
    assets?: { path: string; bytes: string }[];
}[] = [
    {
        id: 'report',
        name: 'Report',
        filename: 'Report.litryn',
        description: 'A story with heading styles on one flow; pages grow with the text.',
        source: report,
    },
    {
        id: 'fixed-page',
        name: 'Fixed page',
        filename: 'Fixed page.litryn',
        description: 'One page of placed frames and a rule; no generated pages.',
        source: fixedPage,
    },
    {
        id: 'editorial',
        name: 'Editorial',
        filename: 'Editorial.litryn',
        description: 'Fixed cover with an image, a growing body flow and a fixed back page.',
        source: editorial,
        assets: [{ path: 'images/river.png', bytes: river }],
    },
];
