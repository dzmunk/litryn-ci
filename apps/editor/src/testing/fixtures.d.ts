// The native tests' fixtures (tests/fixtures), the documents a unit test compares with and the page a
// component test takes a dialog from (index.html), read as their text.
declare module '*.inc' {
    const text: string;
    export default text;
}
declare module '*.md' {
    const text: string;
    export default text;
}
declare module '*.html' {
    const text: string;
    export default text;
}
