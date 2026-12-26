// The native tests' fixtures a unit test compares with, read as their text (tests/fixtures).
declare module '*.inc' {
    const text: string;
    export default text;
}
