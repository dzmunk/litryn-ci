// What a page is answered of the publishing graph: after an edit most of its tables are as the page
// read them last, and only the others are sent (EDITOR_APP "Reading the publishing graph").

export function graphReads() {
    // A page that read from another host, before a restart, holds nothing this one knows.
    const host = Math.random().toString(36).slice(2);
    let reads = 0,
        last = { name: '', graph: {} };
    // The answer with `graph` for a page holding the read it names `held`: the tables that changed,
    // and the names of those that did not (host/publishing.mjs keeps their arrays).
    return (graph, held) => {
        if (!graph) return { publishing: null };
        const before = last.name === held ? last.graph : {};
        const same = Object.keys(graph).filter(
            (table) => Array.isArray(graph[table]) && graph[table] === before[table],
        );
        last = { name: `${host}-${++reads}`, graph };
        const sent = { ...graph };
        for (const table of same) delete sent[table];
        return { publishing: sent, same, read: last.name };
    };
}
