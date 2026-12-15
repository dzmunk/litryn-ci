declare module '*.litryn' {
    const source: string;
    export default source;
}

declare module '*.png' {
    const base64: string;
    export default base64;
}

declare module '*.jpg' {
    const base64: string;
    export default base64;
}

declare module '*.tif' {
    const base64: string;
    export default base64;
}

declare module '*.pdf' {
    const base64: string;
    export default base64;
}

declare module '*.svg' {
    const base64: string;
    export default base64;
}

declare module '*.icc' {
    const base64: string;
    export default base64;
}

declare module '*.ttf' {
    const base64: string;
    export default base64;
}
declare module '*.ttc' {
    const base64: string;
    export default base64;
}
// A stylesheet import: esbuild bundles it into the one style.css the app ships.
declare module '*.css';
// A stylesheet's text, for a page that adopts it itself (build.mjs, stylesheet-text).
declare module '*.css?text' {
    const text: string;
    export default text;
}
