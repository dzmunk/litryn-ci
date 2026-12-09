// A release file's content-named copy (apps/editor/served_form.mjs writes them): `app.js` with
// SHA-256 3f9a… is served as `app.3f9a….js`, sixteen hex digits, cached as immutable.
export const hashedName = (name, sha256) => {
    const dot = name.lastIndexOf('.');
    const stem = dot > 0 ? name.slice(0, dot) : name;
    return `${stem}.${sha256.slice(0, 16)}${dot > 0 ? name.slice(dot) : ''}`;
};
