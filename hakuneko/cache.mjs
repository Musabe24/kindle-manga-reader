import { AsyncLocalStorage } from 'node:async_hooks';
import { createHash, randomUUID } from 'node:crypto';
import { mkdir, readFile, readdir, rename, rm, stat, unlink, utimes, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { COVER_WIDTH, COVER_HEIGHT } from './cover.mjs';

const root = process.env.HAKUNEKO_CACHE || '/mnt/us/kindlemanga/hakuneko-cache';
const day = 24 * 60 * 60 * 1000;
const mib = 1024 * 1024;
const context = new AsyncLocalStorage();
const refreshing = new Map();
const retryAfter = new Map();
const hotLists = new Map();
let lastTrim = 0;

function key(value) {
    return createHash('sha256').update(JSON.stringify(value)).digest('hex');
}
function report(error) {
    console.warn('HakuNeko-Cache:', error.message);
}

async function read(filename, limit) {
    try {
        if ((await stat(filename)).size > limit) return null;
        return await readFile(filename);
    } catch (error) {
        if (error.code !== 'ENOENT') report(error);
        return null;
    }
}

async function write(filename, data) {
    const temporary = filename + '.' + randomUUID() + '.tmp';
    try {
        await mkdir(path.dirname(filename), { recursive: true });
        await writeFile(temporary, data, { flag: 'wx' });
        await rename(temporary, filename);
    } catch (error) {
        report(error);
    } finally {
        await unlink(temporary).catch(error => { if (error.code !== 'ENOENT') report(error); });
    }
}

async function trimMetadata() {
    if (Date.now() - lastTrim < 60_000) return;
    lastTrim = Date.now();
    const files = [];
    for (const kind of ['lists', 'http', 'covers']) {
        const directory = path.join(root, kind);
        try {
            for (const name of await readdir(directory)) {
                if (!/^[a-f0-9]{64}\.(json|response|cover)$/.test(name)) continue;
                const file = path.join(directory, name);
                const info = await stat(file).catch(() => null);
                if (info?.isFile()) files.push({ file, size: info.size, modified: info.mtimeMs });
            }
        } catch (error) {
            if (error.code !== 'ENOENT') report(error);
        }
    }
    let bytes = 0;
    for (const entry of files.sort((a, b) => b.modified - a.modified)) {
        bytes += entry.size;
        if (bytes > 64 * mib || Date.now() - entry.modified > 60 * day) {
            await unlink(entry.file).catch(error => { if (error.code !== 'ENOENT') report(error); });
        }
    }
}

// A global query may consult existing catalogues, but never refreshes
// sources which do not support title search.
export async function readExistingCatalog(sourceId) {
    const id = key(['titles', sourceId]);
    const hot = hotLists.get(id);
    if (hot && Date.now() - hot.updated < 60 * day) return hot.items;
    const data = await read(path.join(root, 'lists', id + '.json'), 4 * mib);
    if (!data) return null;
    try {
        const record = JSON.parse(data);
        return record.version === 1 && Number.isFinite(record.updated) &&
            Date.now() - record.updated < 60 * day && Array.isArray(record.items) ? record.items : null;
    } catch { return null; }
}

export async function cachedList(identity, maxAge, load, signal) {
    const id = key(identity);
    const filename = path.join(root, 'lists', id + '.json');
    let cached = hotLists.get(id);
    if (!cached) {
        const data = await read(filename, 32 * mib);
        if (data) {
            try {
                const record = JSON.parse(data);
                if (record.version === 1 && Number.isFinite(record.updated) && Array.isArray(record.items))
                    cached = record;
            } catch (error) { report(error); }
        }
        if (cached) remember(id, cached);
    }

    function refresh() {
        const current = refreshing.get(id);
        if (current && !current.signal?.aborted) return current.task;
        const task = context.run(true, async () => {
            signal?.throwIfAborted();
            const items = await load();
            signal?.throwIfAborted();
            if (!items.length) return cached?.items.length ? cached.items : items;
            const record = { version: 1, updated: Date.now(), items };
            remember(id, record);
            retryAfter.delete(id);
            await write(filename, JSON.stringify(record));
            void trimMetadata().catch(report);
            return items;
        }).finally(() => {
            if (refreshing.get(id)?.task === task) refreshing.delete(id);
        });
        refreshing.set(id, { task, signal });
        return task;
    }

    if (!cached) return refresh();
    if (Date.now() - cached.updated >= maxAge && Date.now() >= (retryAfter.get(id) || 0)) {
        retryAfter.set(id, Date.now() + 10 * 60 * 1000);
        void refresh().catch(error => console.warn('Gespeicherte HakuNeko-Liste bleibt nutzbar:', error.message));
    }
    return cached.items;
}

function remember(id, record) {
    hotLists.delete(id);
    hotLists.set(id, record);
    while (hotLists.size > 2) hotLists.delete(hotLists.keys().next().value);
}

export async function conditionalRequest(url, method, headers) {
    if (!context.getStore() || method !== 'GET') return null;
    const filename = path.join(root, 'http', key([url.href, [...headers].sort()]) + '.response');
    const data = await read(filename, 3 * mib + 4096);
    let entry;
    if (data) {
        const end = data.indexOf(10);
        if (end > 0) {
            try { entry = { ...JSON.parse(data.subarray(0, end)), body: data.subarray(end + 1) }; }
            catch (error) { report(error); }
        }
    }
    const outgoing = new Headers(headers);
    if (entry?.etag) outgoing.set('if-none-match', entry.etag);
    if (entry?.lastModified) outgoing.set('if-modified-since', entry.lastModified);
    return { filename, headers: outgoing, entry };
}

export async function saveResponse(cache, response, body) {
    if (!cache || response.status !== 200 || body.length > 3 * mib) return;
    const type = response.headers.get('content-type') || '';
    const etag = response.headers.get('etag');
    const lastModified = response.headers.get('last-modified');
    if (!/json|text\/|xml/i.test(type) || (!etag && !lastModified) ||
        response.headers.has('set-cookie') || /no-store|private/i.test(response.headers.get('cache-control') || '') ||
        response.headers.get('vary')?.includes('*')) return;
    const metadata = Buffer.from(JSON.stringify({ type, etag, lastModified }) + '\n');
    await write(cache.filename, Buffer.concat([metadata, body]));
}

export async function partialDownload(identity, pages) {
    const directory = path.join(root, 'pages', key([identity, pages]));
    try {
        await mkdir(directory, { recursive: true });
        const now = new Date();
        await utimes(directory, now, now);
        const parent = path.dirname(directory);
        const inactive = [];
        for (const name of await readdir(parent)) {
            if (!/^[a-f0-9]{64}$/.test(name)) continue;
            const candidate = path.join(parent, name);
            if (candidate === directory) continue;
            const info = await stat(candidate).catch(() => null);
            if (info?.isDirectory()) inactive.push({ candidate, modified: info.mtimeMs });
        }
        for (const [index, item] of inactive.sort((a, b) => b.modified - a.modified).entries()) {
            if (index >= 1 || Date.now() - item.modified > 7 * day)
                await rm(item.candidate, { recursive: true, force: true });
        }
    } catch (error) { report(error); }
    return {
        load: index => read(path.join(directory, index + '.page'), 32 * mib),
        save: (index, bytes) => write(path.join(directory, index + '.page'), bytes),
        discard: index => unlink(path.join(directory, index + '.page')).catch(error => {
            if (error.code !== 'ENOENT') report(error);
        }),
        clear: () => rm(directory, { recursive: true, force: true }).catch(report),
    };
}


export async function cachedCover(identity, load) {
    const filename = path.join(root, 'covers', key(identity) + '.cover');
    const data = await read(filename, COVER_WIDTH * COVER_HEIGHT + 4);
    let cached;
    if (data?.length >= 4) {
        const width = data.readUInt16LE(0);
        const height = data.readUInt16LE(2);
        if (width > 0 && width <= COVER_WIDTH && height > 0 && height <= COVER_HEIGHT &&
            data.length === width * height + 4) {
            cached = { width, height, pixels: data.subarray(4) };
            const info = await stat(filename).catch(() => null);
            if (info && Date.now() - info.mtimeMs < 14 * day) return cached;
        }
    }
    try {
        const cover = await load();
        if (!cover) return cached || null;
        const header = Buffer.alloc(4);
        header.writeUInt16LE(cover.width, 0);
        header.writeUInt16LE(cover.height, 2);
        await write(filename, Buffer.concat([header, cover.pixels]));
        void trimMetadata().catch(report);
        return cover;
    } catch (error) {
        if (cached) return cached;
        throw error;
    }
}
