const maxPerSource = 20;
export const maxHits = 384;
const concurrency = 5;

function fold(value) {
    return value.normalize('NFKD').replace(/\p{M}/gu, '').toLowerCase()
        .replace(/[^\p{L}\p{N}]+/gu, ' ').trim();
}

function score(item, needle) {
    return Math.max(0, ...[item.title, ...(item.aliases || [])].map(value => {
        if (typeof value !== 'string') return 0;
        const title = fold(value);
        return title === needle ? 3 : title.startsWith(needle + ' ') ? 2 : title.includes(needle) ? 1 : 0;
    }));
}

export async function searchSources(entries, phrase, search, signal, report) {
    const needle = fold(phrase);
    if (!needle) throw new Error('Bitte einen Titel eingeben.');
    const counts = { searched: 0, failed: 0, skipped: 0, total: entries.length };
    let cursor = 0, available = 0, deferredCount = 0, truncated = false;
    const deferred = [];
    async function lane() {
        while (!signal.aborted && cursor < entries.length) {
            const entry = entries[cursor++];
            let rows = [];
            try {
                const hits = await search(entry, phrase, signal, needle);
                if (signal.aborted) return;
                if (hits === null) counts.skipped++;
                else {
                    counts.searched++;
                    const ranked = hits.map(item => ({ item, rank: score(item, needle) }))
                        .filter(hit => hit.rank).sort((a, b) => b.rank - a.rank);
                    if (ranked.length > maxPerSource) truncated = true;
                    const first = ranked.slice(0, maxPerSource);
                    const exact = first.filter(hit => hit.rank === 3);
                    rows = exact.slice(0, maxHits - available).map(hit => hit.item);
                    if (exact.length > rows.length) truncated = true;
                    available += rows.length;
                    const related = first.filter(hit => hit.rank < 3);
                    const extra = related.slice(0, maxHits - deferredCount).map(hit => hit.item);
                    if (related.length > extra.length) truncated = true;
                    if (extra.length) deferred.push({ entry, rows: extra });
                    deferredCount += extra.length;
                }
            } catch {
                if (signal.aborted) return;
                counts.failed++;
            }
            const done = counts.searched + counts.failed + counts.skipped;
            if (rows.length || done % 24 === 0)
                report({ ...counts, rows, entry, truncated, done: false });
        }
    }
    await Promise.all(Array.from({ length: Math.min(concurrency, entries.length) }, lane));
    // Keep exact matches together, with no row swapping during a touch. Once
    // all exact hits have arrived, append variations without moving anything.
    for (const result of deferred) {
        const rows = result.rows.slice(0, maxHits - available);
        if (result.rows.length > rows.length) truncated = true;
        if (rows.length) report({ ...counts, rows, entry: result.entry, truncated, done: false });
        available += rows.length;
    }
    report({ ...counts, rows: [], truncated, done: true });
}
