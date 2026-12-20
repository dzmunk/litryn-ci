// The engine routes a page's capability path answers: the service worker forwards them for
// frame navigations and browser/start.mjs answers the page's own fetches. One list for both.
export const engineRoute = (route) =>
    /^(state|source|lease|release|command|open|new|rename|render|format-state|composition-state|paragraph-settings|style-settings|story-settings|publishing-state|command-schema|library-state|library-read|library-supply|layout-facts|preflight|proof-export|project-snapshot|recovery-files|extract-text|reveal|outline|text-objects|value-given|find|explain|embedding-licensed)$/.test(
        route,
    ) || route.startsWith('artifact/');
