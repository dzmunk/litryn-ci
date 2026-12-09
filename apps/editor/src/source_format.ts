export type SourceFormat = 'readable' | 'compact';
let format: SourceFormat = 'readable';
try {
    if (localStorage.getItem('litryn-source-format') === 'compact') format = 'compact';
} catch {
    /* Browser storage is optional. */
}
export function generatedSourceFormat() {
    return format;
}
export function setGeneratedSourceFormat(value: SourceFormat) {
    format = value;
    try {
        localStorage.setItem('litryn-source-format', value);
    } catch {
        /* Keep this tab's choice. */
    }
}
