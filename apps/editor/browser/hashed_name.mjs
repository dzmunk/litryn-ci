// A release file's content-named copy (apps/editor/served_form.mjs writes them): `app.js` with
// SHA-256 3f9a… is served as `app.3f9a….js`, sixteen hex digits, cached as immutable. A chunk of
// the app's code is named by its content already (`chunk-<esbuild's content hash>.js`, which the
// code that imports it names): it is served under that name, as immutable as the others.
export const contentNamed = (name) => /^chunk-[A-Z0-9]{8}\.js$/.test(name);
export const hashedName = (name, sha256) => {
    if (contentNamed(name)) return name;
    const dot = name.lastIndexOf('.');
    const stem = dot > 0 ? name.slice(0, dot) : name;
    return `${stem}.${sha256.slice(0, 16)}${dot > 0 ? name.slice(dot) : ''}`;
};
