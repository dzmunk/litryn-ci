// The editor's icon module, generated from the vendored Lucide icons (dependencies/lucide).
//
//   node tools/editor_icons.mjs           check apps/editor/src/ui/kit/icon_data.ts against them
//   node tools/editor_icons.mjs --write   write it
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { iconModule } from '../apps/editor/vendored.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const target = path.join(root, 'apps/editor/src/ui/kit/icon_data.ts');
const text = await iconModule(root);
if (process.argv.includes('--write')) await fs.writeFile(target, text);
else if ((await fs.readFile(target, 'utf8').catch(() => '')) !== text) {
    console.error(
        'icon_data.ts differs from dependencies/lucide: run node tools/editor_icons.mjs --write',
    );
    process.exit(1);
} else console.log('PASS: the icon module equals the vendored Lucide icons');
