import { setTimeout as delay } from 'node:timers/promises';
import { readFile, readdir } from 'node:fs/promises';
import { createHash, randomUUID } from 'node:crypto';
import { createWriteStream } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { parseHTML, DOMParser } from 'linkedom';
import { transliterate } from 'transliteration';
import { PNG } from 'pngjs';
import { decodeAvifImage, isAvif } from './avif.mjs';
import { decodeWebPImage, loadCover, pageBitmap } from './cover.mjs';
import { normalizeTags } from './source-filters.mjs';
import { installConnectorDOM } from './connector-dom.mjs';
import { favorites, seriesKey } from './favorites.mjs';
import { cachedCover, cachedList, partialDownload, readExistingCatalog } from './cache.mjs';

const base = path.dirname(fileURLToPath(import.meta.url));
const requireFile = createRequire(import.meta.url);
const vendor = process.env.HAKUNEKO_VENDOR || path.join(base, 'vendor');
const fromVendor = relative => import(pathToFileURL(path.join(vendor, relative)).href);
const nativeFetch = globalThis.fetch;
const sources = new Map();
const manga = new Map();
const globalManga = new Map();
const mangaFavorites = favorites('manga');
export const batchLimit = 20;
let chapterSession, onlineSession;
let next = 1;

export async function initialize(fetchPublic, manifest) {
    const { default: Enums } = await fromVendor('mjs/engine/Enums.mjs');
    const { default: Storage } = await fromVendor('mjs/engine/Storage.mjs');
    const storage = Object.create(Storage.prototype);
    storage.platform = 'linux';
    globalThis.Engine = {
        Enums, Storage: storage, Settings: { chapterFormat: { value: '.pdf' } },
        Request: {
            async fetchUI(request, script) {
                if (script) throw new Error('Diese Quelle braucht einen interaktiven Browser.');
                const response = await fetch(request);
                if (!response.ok) throw new Error('Quelle antwortet mit HTTP ' + response.status);
                await response.arrayBuffer();
            },
        },
    };
    globalThis.window = globalThis;
    globalThis.document = parseHTML('<html><body></body></html>').document;
    globalThis.DOMParser = DOMParser;
    const { default: Connector } = await fromVendor('mjs/engine/Connector.mjs');
    globalThis.location = installConnectorDOM(Connector, document);
    globalThis.EventListener = Enums.EventListener;
    for (const [name, file] of Object.entries({
        CryptoJS: 'crypto-js.min.js', JSZip: 'jszip.min.js', protobuf: 'protobufjs.min.js',
        OAuth: 'oauth-1.0a.min.js', EXIF: 'exif-js.min.js',
    })) {
        globalThis[name] = requireFile(path.join(vendor, 'js', file));
    }
    globalThis.FileReader = class {
        readAsArrayBuffer(blob) {
            blob.arrayBuffer().then(result => this.onload?.({ target: { result } }),
                error => this.onerror?.({ target: { error } }));
        }
        readAsDataURL(blob) {
            blob.arrayBuffer().then(result => this.onload?.({ target: {
                result: 'data:' + blob.type + ';base64,' + Buffer.from(result).toString('base64'),
            } }), error => this.onerror?.({ target: { error } }));
        }
    };
    globalThis.createImageBitmap = async blob => {
        const image = await imageData(blob);
        const pdf = new (pdfkit())({ autoFirstPage: false });
        const dimensions = pdf.openImage(image.buffer.slice(image.byteOffset, image.byteOffset + image.length));
        return { width: dimensions.width, height: dimensions.height };
    };
    globalThis.fetch = async (input, init) => {
        const request = new Request(input, init);
        const url = new URL(request.url);
        if (url.protocol === 'connector:') {
            const connector = await plugin(url.hostname);
            const response = await connector.handleConnectorURI(url);
            return new Response(response.data, { headers: { 'Content-Type': response.mimeType } });
        }
        if (url.protocol === 'blob:' || url.protocol === 'data:') return nativeFetch(request);
        return fetchPublic(request);
    };
    if (manifest) {
        for (const entry of manifest) sources.set(entry.id, entry);
    } else {
        const files = (await readdir(path.join(vendor, 'mjs/connectors')))
            .filter(file => /^[^./][^/]*\.mjs$/.test(file));
        for (const file of files) {
            try {
                const { default: Connector } = await fromVendor('mjs/connectors/' + file);
                const instance = new Connector();
                if (typeof instance.id === 'string' && instance.id && typeof instance.label === 'string' && instance.label) {
                    sources.set(instance.id, { id: instance.id, label: instance.label, file, tags: normalizeTags(instance.tags), titleSearch: typeof instance._searchPublicMangas === 'function' });
                }
            } catch (error) {
                if (process.env.HAKUNEKO_DEBUG_MANIFEST) console.error(file, error.message);
            }
        }
    }
    return [...sources.values()].sort((left, right) => left.label.localeCompare(right.label));
}

const active = new Map();
async function plugin(id) {
    const entry = sources.get(id);
    if (!entry) throw new Error('Unbekannte Quelle.');
    if (!active.has(id)) {
        const { default: Connector } = await fromVendor('mjs/connectors/' + entry.file);
        active.set(id, new Connector());
    }
    return active.get(id);
}

function callbackResult(callbackOperation) {
    return new Promise((resolve, reject) => {
        const operation = callbackOperation((error, result) => {
            if (error) reject(error);
            else if (!Array.isArray(result)) reject(new Error('Die Quelle hat keine Liste geliefert.'));
            else resolve(result);
        });
        Promise.resolve(operation).catch(reject);
    });
}

function display(label, query) {
    const needle = query.toLowerCase();
    return !needle || label.toLowerCase().includes(needle) ||
        (/[^\x00-\x7f]/.test(label) && transliterate(label).toLowerCase().includes(needle));
}
function page(items, offset, makeRow) {
    return { total: items.length, rows: items.slice(offset, offset + 8).map(makeRow) };
}
function record(records, value, label) {
    const id = String(next++);
    records.set(id, value);
    if (records.size > 256) records.delete(records.keys().next().value);
    return { id, label };
}

function normalizeMangaRows(items) {
    if (!Array.isArray(items)) throw new Error('Die Quelle hat keine Titelliste geliefert.');
    const seen = new Set();
    const unique = [];
    for (const item of items) {
        if (!item || typeof item.title !== 'string' || !item.title.trim() ||
            item.id == null || seen.has(item.id)) continue;
        seen.add(item.id);
        const cover = [item.coverUrl, item.coverURL, item.cover, item.thumbnail, item.image]
            .find(value => typeof value === 'string');
        unique.push({ id: item.id, title: item.title, cover });
    }
    return unique;
}

async function fetchCatalog(connector) {
    return normalizeMangaRows(await callbackResult(done => connector._getMangaList(done)));
}

async function findTitles(source, query, progress, signal) {
    const needle = query.trim();
    if (needle && typeof source._searchPublicMangas === 'function') {
        progress('Suche auf der Webseite');
        return cachedList(['title-search', source.id, needle], 24 * 60 * 60 * 1000, async () => {
            const connector = new source.constructor();
            return normalizeMangaRows(await connector._searchPublicMangas(needle));
        }, signal);
    }
    progress('Titelliste wird geladen');
    const titles = await catalog(source, signal);
    progress('Titelliste wird durchsucht');
    return titles.filter(item => display(item.title, query));
}

async function catalog(source, signal) {
    return cachedList(['titles', source.id], 24 * 60 * 60 * 1000, async () =>
        (await fetchCatalog(new source.constructor()))
            .sort((left, right) => left.title.localeCompare(right.title, undefined, { numeric: true })), signal);
}

export async function probeCatalog(id, hasLiveResponse) {
    // Match the reader's parser but do not consult its offline title cache.
    const source = await plugin(id);
    try {
        const connector = new source.constructor();
        const items = await fetchCatalog(connector);
        if (!items.length) return false;
        if (hasLiveResponse()) return true;
        // Some sources return a hard-coded series without a network request.
        // Confirm that one of these entries actually provides a live chapter list.
        const first = items[0];
        const rows = await callbackResult(done => connector._getChapterList({
            id: first.id, title: first.title, cover: first.cover, connector,
        }, done));
        return hasLiveResponse() && rows.some(row => row?.id != null && typeof row.title === 'string' && row.title.trim());
    } finally { active.delete(id); }
}

export function clearGlobalManga() {
    globalManga.clear();
}

export function registerGlobalManga(source, item) {
    const id = String(next++);
    globalManga.set(id, { id: item.id, title: item.title, sourceId: source.id });
    return { id, label: item.title, source: source.label };
}

export async function searchGlobalSource(entry, query) {
    let rows;
    if (entry.id === 'mangadex') {
        // Normal public title endpoint. Do not relabel the source, restrict
        // chapter languages, or change the existing per-source chapter flow.
        const uri = new URL('/manga', 'https://api.mangadex.org');
        uri.searchParams.set('title', query);
        uri.searchParams.set('limit', '30');
        uri.searchParams.set('order[relevance]', 'desc');
        const response = await fetch(uri, { headers: { accept: 'application/json' } });
        if (!response.ok) throw new Error('MangaDex HTTP ' + response.status);
        const result = await response.json();
        if (result.result !== 'ok' || !Array.isArray(result.data)) throw new Error('Ungueltige MangaDex-Antwort.');
        rows = result.data.map(item => {
            const { title = {}, altTitles = [] } = item.attributes || {};
            const aliases = [...Object.values(title), ...altTitles.flatMap(value => Object.values(value))];
            return { id: item.id, title: title.en || title['ja-ro'] || aliases[0], aliases };
        });
    } else if (entry.titleSearch) {
        const source = await plugin(entry.id);
        const connector = new source.constructor();
        rows = await connector._searchPublicMangas(query);
    } else {
        rows = await readExistingCatalog(entry.id);
        if (rows === null) return null;
    }
    const aliases = entry.id === 'mangadex' ? new Map(rows.map(row => [row.id, row.aliases])) : null;
    return normalizeMangaRows(rows).map(row => ({ ...row, aliases: aliases?.get(row.id) }));
}

async function resolveSeries(id) {
    const series = manga.get(id) || globalManga.get(id);
    if (!series) throw new Error('Manga-Liste erneut oeffnen.');
    return series.connector ? series : { ...series, connector: await plugin(series.sourceId) };
}

async function getChapters(id) {
    const series = await resolveSeries(id);
    const rows = await cachedList(['chapters', series.connector.id, series.id], 60 * 60 * 1000, async () => {
        const connector = new series.connector.constructor();
        const list = await callbackResult(done => connector._getChapterList({ ...series, connector }, done));
        return list.filter(item => item && typeof item.title === 'string' && item.id != null)
            .map(({ id, title, language }) => ({ id, title, language }));
    });
    return { series, rows };
}

let PDF;
function pdfkit() {
    return PDF ||= requireFile(path.join(vendor, 'js/pdfkit.standalone.js'));
}
async function imageData(image) {
    const bytes = Buffer.from(await image.arrayBuffer());
    if (bytes[0] === 0xff && bytes[1] === 0xd8 || bytes.subarray(0, 8).equals(Buffer.from('89504e470d0a1a0a', 'hex'))) {
        return bytes;
    }
    const webp = bytes.subarray(0, 4).toString() === 'RIFF' && bytes.subarray(8, 12).toString() === 'WEBP';
    if (webp || isAvif(bytes)) {
        const decoded = webp ? await decodeWebPImage(bytes, 32_000_000) : await decodeAvifImage(bytes);
        return PNG.sync.write({ width: decoded.width, height: decoded.height, data: Buffer.from(decoded.data) });
    }
    throw new Error('Nicht unterstuetztes Bildformat. Erwartet werden JPEG, PNG, WebP oder AVIF.');
}

export async function makePDF(images, filename, onWritten = () => {}) {
    const pdf = new (pdfkit())({ autoFirstPage: false });
    const output = createWriteStream(filename, { flags: 'wx' });
    const finished = new Promise((resolve, reject) => {
        output.once('finish', resolve);
        output.once('error', reject);
        output.once('close', () => {
            if (!output.writableFinished) reject(new Error('PDF-Ausgabe unvollstaendig.'));
        });
        pdf.once('error', reject);
    });
    finished.catch(() => {});
    try {
        pdf.pipe(output);
        let pages = 0;
        for await (const image of images) {
            if (!image.size || image.size > 32 * 1024 * 1024) throw new Error('Seite ist leer oder zu gross.');
            const bytes = await imageData(image);
            const decoded = pdf.openImage(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.length));
            if (!decoded.width || !decoded.height) throw new Error('Ungueltige Bilddimensionen.');
            const width = 1600 * decoded.width / decoded.height;
            pdf.addPage({ size: [width, 1600] });
            pdf.image(decoded, 0, 0, { width, height: 1600 });
            pages++;
            onWritten(pages);
        }
        if (!pages) throw new Error('Das Kapitel ist leer.');
        pdf.end();
        await finished;
        return pages;
    } catch (error) {
        output.destroy();
        await finished.catch(() => {});
        throw error;
    }
}

export async function run({ action, id, query, offset, signal }, target, progress = () => {}) {
    if (action === 'sources') {
        const sorted = [...sources.values()].sort((left, right) => left.label.localeCompare(right.label));
        return page(sorted.filter(item => display(item.label, query) || display(item.id, query)), offset,
            item => ({ id: item.id, label: item.label }));
    }
    if (action === 'titles') {
        const source = await plugin(id);
        const items = await findTitles(source, query, progress, signal);
        const saved = await mangaFavorites.list();
        signal?.throwIfAborted();
        return page(items, offset, item => ({
            ...record(manga, { ...item, connector: source }, item.title),
            starred: saved.has(seriesKey(source.id, item.id)),
        }));
    }
    if (action === 'favorite-manga') {
        const saved = await mangaFavorites.list(true);
        const items = [...saved.values()].filter(item => sources.has(item.source) && display(item.title, query))
            .sort((a, b) => a.title.localeCompare(b.title, undefined, { numeric: true }) ||
                sources.get(a.source).label.localeCompare(sources.get(b.source).label));
        return page(items, offset, item => ({
            ...record(manga, { id: item.id, title: item.title, cover: item.cover, sourceId: item.source },
                sources.get(item.source).label + ': ' + item.title),
            starred: true,
        }));
    }
    if (action === 'star-manga') {
        const series = manga.get(id) || globalManga.get(id);
        if (!series) throw new Error('Manga-Liste erneut oeffnen.');
        return mangaFavorites.toggle({ source: series.connector?.id ?? series.sourceId, id: series.id,
            title: series.title.slice(0, 512), cover: series.cover?.length <= 4096 ? series.cover : undefined });
    }
    if (action === 'cover') {
        const series = await resolveSeries(id);
        progress('Titelbild wird geladen');
        return cachedCover([series.connector.id, series.id], () => loadCover(series));
    }
    if (action === 'chapters') {
        progress('Kapitel werden geladen');
        // Keep one frozen list across paging so marked chapters cannot point
        // at a different episode if the cache refreshes in the background.
        if (id !== chapterSession?.id) {
            const { series, rows } = await getChapters(id);
            chapterSession = { id, series, rows };
        }
        const { rows, series } = chapterSession;
        const readingKey = createHash('sha256').update(seriesKey(series.connector.id, series.id)).digest('hex');
        return { total: rows.length, readingKey, rows: rows.slice(offset, offset + 8).map((item, index) => ({
            id: id + '.' + (offset + index).toString(36),
            label: item.title + (item.language ? ' [' + item.language + ']' : ''),
        })) };
    }
    if (action === 'read-close') {
        onlineSession = undefined;
        return null;
    }
    if (action === 'read-open') {
        onlineSession = undefined;
        const chapter = findChapter(id);
        const source = chapter.manga.connector;
        const pages = await chapterPages(chapter);
        const session = { token: randomUUID(), source, pages, lastFetch: 0 };
        const frame = await readPage(session, 0);
        onlineSession = session;
        return frame;
    }
    if (action === 'read-page') {
        if (onlineSession?.token !== id) throw new Error('Kapitel bitte erneut oeffnen.');
        return readPage(onlineSession, offset, signal);
    }
    if (action === 'download') {
        return downloadChapter(findChapter(id), target, progress);
    }
    if (action === 'batch-download') {
        const ids = id.split(',');
        if (ids.length > batchLimit || !ids.length || new Set(ids).size !== ids.length)
            throw new Error('Ungueltige Kapitelauswahl.');
        const selected = ids.map(findChapter);
        const entries = [];
        for (const [index, chapter] of selected.entries()) {
            const title = chapter.title + (chapter.language ? ' [' + chapter.language + ']' : '');
            const heading = (index + 1) + '/' + selected.length + ': ' + title.slice(0, 100);
            progress(heading + ' - wird vorbereitet', index, selected.length);
            try {
                const result = await downloadChapter(chapter, target, (label, done, total) =>
                    progress(heading + ' - ' + label + (total ? ' (' + done + '/' + total + ')' : ''),
                             index, selected.length));
                entries.push({ title, status: result.existing ? 'EXISTING' : 'SAVED' });
            } catch (error) {
                entries.push({ title, status: 'FAILED', error });
            }
            progress(heading + ' - verarbeitet', index + 1, selected.length);
        }
        return entries;
    }
    throw new Error('Unbekannte Aktion.');
}


function findChapter(token) {
    const match = /^(\d+)\.([a-z0-9]+)$/.exec(token);
    const index = match ? Number.parseInt(match[2], 36) : -1;
    const value = match && Number.isSafeInteger(index) && match[1] === chapterSession?.id &&
        index.toString(36) === match[2] ? chapterSession.rows[index] : null;
    if (!value) throw new Error('Kapitelliste erneut oeffnen.');
    return { ...value, manga: chapterSession.series };
}

async function chapterPages(chapter) {
    const source = chapter.manga.connector;
    const pages = await callbackResult(done => source._getPageList(chapter.manga, chapter, done));
    if (!pages.length || pages.length > 300) throw new Error('Keine unterstuetzte Seitenliste.');
    return pages;
}

async function readPage(session, index, signal) {
    if (!Number.isInteger(index) || index < 0 || index >= session.pages.length)
        throw new Error('Diese Seite gibt es nicht.');
    const interval = Math.max(100, Number(session.source.config?.throttle?.value) || 0);
    const wait = interval - (Date.now() - session.lastFetch);
    if (wait > 0) await delay(wait, undefined, { signal });
    signal?.throwIfAborted();
    session.lastFetch = Date.now();
    const response = await fetch(session.pages[index], session.source.requestOptions);
    if (!response.ok) throw new Error('Bildquelle antwortet mit HTTP ' + response.status);
    const bytes = Buffer.from(await response.arrayBuffer());
    signal?.throwIfAborted();
    const bitmap = await pageBitmap(bytes);
    return { ...bitmap, token: session.token, index, total: session.pages.length };
}

async function downloadChapter(chapter, target, progress) {
    const { manga: series } = chapter;
    const source = series.connector;
    return target(chapter, async () => {
        progress('Seitenliste wird geladen');
        const pages = await chapterPages(chapter);
        const cache = await partialDownload([source.id, series.id, chapter.id], pages);
        async function* images() {
            let stored = 0;
            for (const [index, target] of pages.entries()) {
                let bytes = await cache.load(index);
                const restored = Boolean(bytes);
                if (bytes) {
                    stored += bytes.byteLength;
                } else {
                    const response = await fetch(target, source.requestOptions);
                    if (!response.ok) throw new Error('Bildquelle antwortet mit HTTP ' + response.status);
                    bytes = Buffer.from(await response.arrayBuffer());
                    if (bytes.byteLength && bytes.byteLength <= 32 * 1024 * 1024 &&
                        stored + bytes.byteLength <= 160 * 1024 * 1024) {
                        await cache.save(index, bytes);
                        stored += bytes.byteLength;
                    }
                }
                let consumed = false;
                try {
                    yield new Blob([bytes]);
                    consumed = true;
                } finally {
                    if (!consumed) await cache.discard(index);
                }
                if (!restored) {
                    const delay = Math.max(100, Number(source.config?.throttle?.value) || 0);
                    await new Promise(resolve => setTimeout(resolve, delay));
                }
            }
        }
        return { images: images(), count: pages.length, clear: cache.clear };
    }, progress);
}
