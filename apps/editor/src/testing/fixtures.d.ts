// The native tests' fixtures (tests/fixtures) and the documents a unit test compares with, read as
// their text.
declare module '*.inc' {
    const text: string;
    export default text;
}
declare module '*.md' {
    const text: string;
    export default text;
}
