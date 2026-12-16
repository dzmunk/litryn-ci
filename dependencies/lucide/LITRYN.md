# Lucide icons

Unmodified SVG files of `lucide-static` 1.73.0 (<https://lucide.dev>), taken from the npm
release archive <https://registry.npmjs.org/lucide-static/-/lucide-static-1.73.0.tgz>
(integrity and SHA-256 in [the manifest](LITRYN_VENDORED.json)). [ISC licence](LICENSE).

Only the icons of the editor's approved workspace design are retained, under `icons/`, each with
its upstream path and SHA-256 in the manifest. `tools/editor_icons.mjs` turns them into the
generated `apps/editor/src/ui/kit/icon_data.ts`; `apps/editor/build.mjs` and
`tools/validate.py modules` refuse a retained file whose bytes differ from the manifest, a file
the manifest lacks, and a generated module that differs from its icons.

To add an icon: download the archive above, check its integrity, copy `package/icons/<name>.svg`
here unchanged, add its record to the manifest, and run `node tools/editor_icons.mjs --write`.
