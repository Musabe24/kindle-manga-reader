import { mkdir, readFile, rename, stat, unlink, writeFile } from 'node:fs/promises';
import { randomUUID } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import path from 'node:path';

const day = 24 * 60 * 60 * 1000;

export const scanConcurrency = 100;
export const sourceStates = Object.freeze(['catalog', 'reachable', 'temporary', 'unavailable']);

export function sourceOutcome({ ok, reachable, temporary, needsLarge, retryAfter = 0 }) {
    return {
        state: ok ? 'catalog' : temporary ? 'temporary' : reachable ? 'reachable' : 'unavailable',
        retry: ok ? null : temporary ? 'temporary' : needsLarge ? 'large' : null,
        retryAfter,
    };
}

// Retry-After can be either a number of seconds or an HTTP date.
export function retryAfterTime(value, now = Date.now()) {
    if (!value) return 0;
    const field = value.trim();
    const retry = /^\d+$/.test(field) ? now + Number(field) * 1000 : Date.parse(field);
    return Number.isFinite(retry) ? Math.max(now, retry) : 0;
}

export async function finishSourceRetries(results, probe, signal, progress, {
    now = Date.now, wait = (ms, abort) => sleep(ms, undefined, { signal: abort }),
    backoff = 2000, waitBudget = 8000,
} = {}) {
    let finished = [...results.values()].filter(item => !item.retry).length;
    // Large bodies and retries run individually. Don't block a ready retry
    // behind a Retry-After deadline or add their waiting times together.
    const queuedAt = now();
    const retries = [...results]
        .filter(([, outcome]) => outcome.retry)
        .map(([id, outcome]) => ({
            id, reason: outcome.retry, ready: outcome.retry === 'large' ? queuedAt :
                Math.max(queuedAt + backoff, outcome.retryAfter || 0),
        }))
        .sort((a, b) => a.ready - b.ready);
    for (const { id, reason, ready } of retries) {
        signal.throwIfAborted();
        if (ready - queuedAt <= waitBudget) {
            progress(reason, finished);
            const remaining = ready - now();
            if (remaining > 0) await wait(remaining, signal);
            signal.throwIfAborted();
            results.set(id, await probe(id, signal));
        }
        finished++;
        progress(null, finished);
    }
    return results;
}

export async function scanSources(entries, probe, signal, progress) {
    const results = new Map();
    const active = new Set();
    let next = 0;
    async function lane() {
        while (!signal.aborted && next < entries.length) {
            const entry = entries[next++];
            active.add(entry.id);
            progress(results.size, entries.length, active.size);
            try {
                const ok = await probe(entry.id, signal);
                if (!signal.aborted) results.set(entry.id, ok);
            } finally { active.delete(entry.id); }
            progress(results.size, entries.length, active.size);
        }
    }
    const settled = await Promise.allSettled(Array.from(
        { length: Math.min(scanConcurrency, entries.length) }, lane));
    signal.throwIfAborted();
    const failed = settled.find(result => result.status === 'rejected');
    if (failed) throw failed.reason;
    return results;
}

export function sourceChecks(file, now = Date.now) {
    const records = new Map();
    const fresh = time => Number.isFinite(time) && time <= now() && now() - time < day;
    return {
        async load() {
            try {
                if ((await stat(file)).size > 512 * 1024) return;
                const data = JSON.parse(await readFile(file, 'utf8'));
                if (![1, 2].includes(data.version) || !Array.isArray(data.records)) return;
                for (const row of data.records) {
                    if (!Array.isArray(row) || typeof row[0] !== 'string' || row[0].length > 200 || !fresh(row[2]))
                        continue;
                    // Old negatives didn't distinguish network and catalog failures.
                    const state = data.version === 1 ? row[1] === true ? 'catalog' : undefined : row[1];
                    if (sourceStates.includes(state)) records.set(row[0], { state, time: row[2] });
                }
            } catch (error) {
                if (error.code !== 'ENOENT') console.warn('HakuNeko-Quellencheck:', error.message);
            }
        },
        status(id) {
            const row = records.get(id);
            return row && fresh(row.time) ? row.state : undefined;
        },
        passed(id) {
            const row = records.get(id);
            return row?.state === 'catalog' && fresh(row.time);
        },
        async save(batch) {
            for (const [id, row] of records) {
                if (!fresh(row.time)) records.delete(id);
            }
            const time = now();
            for (const [id, state] of batch) {
                if (sourceStates.includes(state)) records.set(id, { state, time });
            }
            const temporary = file + '.' + randomUUID() + '.tmp';
            try {
                await mkdir(path.dirname(file), { recursive: true });
                const rows = [...records].map(([id, row]) => [id, row.state, row.time]);
                await writeFile(temporary, JSON.stringify({ version: 2, records: rows }), { flag: 'wx' });
                await rename(temporary, file);
            } catch (error) {
                console.warn('HakuNeko-Quellencheck:', error.message);
            } finally { await unlink(temporary).catch(() => {}); }
        },
    };
}
