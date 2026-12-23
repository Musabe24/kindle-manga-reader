import http from 'node:http';
import { AsyncLocalStorage } from 'node:async_hooks';
import { setMaxListeners } from 'node:events';
import dns from 'node:dns';
import { BlockList, isIP } from 'node:net';
import { access, mkdir, readFile, rename, unlink, writeFile } from 'node:fs/promises';
import { randomUUID } from 'node:crypto';
import { isMainThread, parentPort, Worker } from 'node:worker_threads';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Agent, fetch } from 'undici';
import { PNG } from 'pngjs';
import { transliterate } from 'transliteration';
import { matchSources, sourceFilterOptions } from './source-filters.mjs';
import { favorites } from './favorites.mjs';
import { initialize, run, makePDF, probeCatalog, searchGlobalSource, registerGlobalManga, clearGlobalManga } from './engine.mjs';
import { conditionalRequest, saveResponse } from './cache.mjs';
import { searchSources } from './global-search.mjs';
import { finishSourceRetries, retryAfterTime, scanConcurrency, scanSources, sourceChecks, sourceOutcome } from './source-check.mjs';

const service = path.dirname(fileURLToPath(import.meta.url));
const port = Number(process.env.KINDLE_HAKUNEKO_PORT || 8765);
const library = process.env.KINDLE_LIBRARY || '/mnt/us/documents/Manga/HakuNeko';
const probeContext = new AsyncLocalStorage();
const onlineContext = new AsyncLocalStorage();
const titleListContext = new AsyncLocalStorage();
const globalContext = new AsyncLocalStorage();
const fastProbeLimit = 12_000;
const slowProbeLimit = 40_000;
const temporaryHTTP = new Set([408, 425, 429, 500, 502, 503, 504]);
const temporaryNetwork = new Set(['TimeoutError', 'ETIMEDOUT', 'EAI_AGAIN', 'ENETUNREACH',
    'EHOSTUNREACH', 'ECONNRESET', 'UND_ERR_CONNECT_TIMEOUT', 'UND_ERR_HEADERS_TIMEOUT',
    'UND_ERR_BODY_TIMEOUT', 'UND_ERR_SOCKET']);
const fastProbeBytes = 768 * 1024;
const denied = new BlockList();
for (const [prefix, bits] of [
    ['0.0.0.0', 8], ['10.0.0.0', 8], ['100.64.0.0', 10], ['127.0.0.0', 8],
    ['169.254.0.0', 16], ['172.16.0.0', 12], ['192.0.0.0', 24], ['192.168.0.0', 16],
    ['192.0.2.0', 24], ['198.18.0.0', 15], ['198.51.100.0', 24], ['203.0.113.0', 24],
    ['224.0.0.0', 3],
]) denied.addSubnet(prefix, bits);

const connect = { lookup(host, options, done) {
    dns.lookup(host, { family: 4, all: true }, (error, records) => {
        if (error) return done(error);
        const permitted = records.filter(record => !denied.check(record.address));
        if (!permitted.length) return done(new Error('Quelle verweist auf eine interne Adresse.'));
        if (options.all) return done(null, permitted);
        done(null, permitted[0].address, 4);
    });
} };
const dispatcher = new Agent({ connect });
const scanDispatcher = new Agent({ connect, connections: 4, keepAliveTimeout: 1000, keepAliveMaxTimeout: 3000 });

const connectionErrors = new Map([
    ['ENOTFOUND', 'DNS: Die Adresse der Quelle wurde nicht gefunden.'],
    ['EAI_AGAIN', 'DNS: Die Namensaufloesung antwortet gerade nicht.'],
    ['ENETUNREACH', 'Kein Internetzugang. WLAN am Kindle pruefen.'],
    ['EHOSTUNREACH', 'Die Quelle ist ueber das WLAN nicht erreichbar.'],
    ['ECONNREFUSED', 'Die Quelle nimmt keine Verbindung an.'],
    ['ECONNRESET', 'Die Quelle hat die Verbindung abgebrochen.'],
    ['UND_ERR_SOCKET', 'Die Quelle hat die Verbindung abgebrochen.'],
    ['ETIMEDOUT', 'Zeitlimit beim Verbinden mit der Quelle.'],
    ['UND_ERR_CONNECT_TIMEOUT', 'Zeitlimit beim Verbinden mit der Quelle.'],
    ['UND_ERR_HEADERS_TIMEOUT', 'Die Quelle antwortet nicht rechtzeitig.'],
    ['UND_ERR_BODY_TIMEOUT', 'Die Uebertragung der Quelle ist zu langsam.'],
    ['UNABLE_TO_GET_ISSUER_CERT_LOCALLY', 'Das TLS-Zertifikat der Quelle ist nicht vertrauenswuerdig.'],
    ['UNABLE_TO_VERIFY_LEAF_SIGNATURE', 'Die Zertifikatskette der Quelle ist unvollstaendig.'],
    ['DEPTH_ZERO_SELF_SIGNED_CERT', 'Die Quelle verwendet ein selbstsigniertes Zertifikat.'],
    ['SELF_SIGNED_CERT_IN_CHAIN', 'Die Zertifikatskette der Quelle ist nicht vertrauenswuerdig.'],
    ['CERT_HAS_EXPIRED', 'Das TLS-Zertifikat der Quelle ist abgelaufen.'],
    ['CERT_NOT_YET_VALID', 'TLS-Zertifikat noch ungueltig. Kindle-Uhrzeit pruefen.'],
    ['ERR_TLS_CERT_ALTNAME_INVALID', 'Das TLS-Zertifikat passt nicht zur Adresse der Quelle.'],
]);

function networkFailure(url, error) {
    const cause = error.cause || error;
    const code = cause.code || error.name;
    const reason = connectionErrors.get(code) ||
        (code === 'TimeoutError' ? 'Zeitlimit der Anfrage erreicht.' : 'Verbindung zur Quelle fehlgeschlagen.');
    console.warn('HakuNeko-Netzwerk:', url.hostname, code, cause.message);
    return new Error(reason + ' (' + url.hostname + ')', { cause });
}

async function fetchPublic(request) {
    let url = new URL(request.url);
    let method = request.method;
    const probe = probeContext.getStore();
    const title = globalContext.getStore();
    const online = onlineContext.getStore();
    if (title && ++title.requests > 8) throw new Error('Zu viele Anfragen fuer diese Titelsuche.');
    const signals = [request.signal, AbortSignal.timeout(24000)];
    if (probe) signals.push(probe.signal);
    if (title) signals.push(title.signal);
    if (online?.signal) signals.push(online.signal);
    const titleListSignal = titleListContext.getStore();
    if (titleListSignal) signals.push(titleListSignal);
    const signal = AbortSignal.any(signals);
    signal.throwIfAborted();
    if (!['GET', 'HEAD', 'POST'].includes(method)) throw new Error('HTTP-Methode nicht unterstützt.');
    let data = request.body ? Buffer.from(await request.arrayBuffer()) : undefined;
    if (data?.length > 2 * 1024 * 1024) throw new Error('Anfrage zu groß.');
    const safeHeaders = new Headers();
    for (const [name, value] of request.headers) {
        if (['accept', 'accept-language', 'content-type', 'referer', 'x-requested-with'].includes(name)) {
            safeHeaders.set(name, value);
        }
        if (name === 'x-referer') safeHeaders.set('referer', value);
    }
    const noteTemporary = error => {
        if (probe && (temporaryNetwork.has(error.cause?.code || error.code || error.name) ||
                      probe.signal.reason?.name === 'TimeoutError')) probe.temporary = true;
    };
    for (let hop = 0; hop < 6; hop++) {
        if (!['https:', 'http:'].includes(url.protocol) || url.username || url.password ||
            (url.port && !(url.protocol === 'https:' && url.port === '44300')) || (isIP(url.hostname) && denied.check(url.hostname)) || url.hostname.startsWith('[')) {
            throw new Error('Nur öffentliche HTTP-Quellen werden geöffnet.');
        }
        const cooldown = probe?.cooldowns.get(url.origin) || 0;
        if (cooldown > Date.now()) {
            probe.temporary = true;
            probe.retryAfter = Math.max(probe.retryAfter, cooldown);
            throw new Error('Quelle begrenzt Anfragen. Spaeter erneut versuchen.');
        }
        const cache = probe || online ? null : await conditionalRequest(url, method, safeHeaders);
        let response;
        try {
            response = await fetch(url, { method, headers: cache?.headers || safeHeaders,
                                         body: data, redirect: 'manual', signal, dispatcher: probe ? scanDispatcher : dispatcher });
        } catch (error) {
            noteTemporary(error);
            throw networkFailure(url, error);
        }
        if (probe) {
            probe.reachable = true;
            if (temporaryHTTP.has(response.status)) {
                probe.temporary = true;
                const originLimited = response.status === 429 || response.status === 503;
                const header = retryAfterTime(response.headers.get('retry-after'));
                // Even without a Retry-After header, reduce pressure on this origin.
                const retry = Math.max(header, originLimited ? Date.now() + 2000 : 0);
                probe.retryAfter = Math.max(probe.retryAfter, retry);
                if (originLimited) {
                    const until = Math.max(retry, probe.cooldowns.get(url.origin) || 0);
                    probe.cooldowns.set(url.origin, until);
                    parentPort.postMessage({ cooldown: [url.origin, until] });
                }
                await response.body?.cancel();
                throw new Error('Voruebergehende Antwort der Quelle (HTTP ' + response.status + ').');
            }
        }
        if (response.status === 304 && cache?.entry) {
            const cached = new Response(cache.entry.body, { headers: {
                'content-type': cache.entry.type, 'content-length': String(cache.entry.body.length),
            } });
            Object.defineProperty(cached, 'url', { value: url.href });
            return cached;
        }
        const redirect = response.headers.get('location');
        if ([301, 302, 303, 307, 308].includes(response.status) && redirect) {
            await response.body?.cancel();
            if (response.status === 303 || ([301, 302].includes(response.status) && method === 'POST')) {
                method = 'GET';
                data = undefined;
            }
            url = new URL(redirect, url);
            continue;
        }
        const rejection = {
            401: 'Die Quelle verlangt eine Anmeldung (HTTP 401).',
            403: 'Die Quelle verweigert den Zugriff (HTTP 403).',
            410: 'Die Quelle hat diesen Inhalt entfernt (HTTP 410).',
            429: 'Die Quelle begrenzt Anfragen (HTTP 429). Spaeter erneut versuchen.',
            451: 'Die Quelle ist am Standort nicht verfuegbar (HTTP 451).',
        }[response.status];
        if (rejection) {
            await response.body?.cancel();
            throw new Error(rejection + ' (' + url.hostname + ')');
        }
        const pieces = [];
        const limit = (title ? 2 : onlineContext.getStore() ? 12 : 32) * 1024 * 1024;
        let size = 0;
        try {
            for await (const chunk of response.body || []) {
                size += chunk.length;
                if (probe && !probe.allowLarge) {
                    probe.bytes += chunk.length;
                    if (probe.bytes > fastProbeBytes) {
                        probe.needsLarge = true;
                        throw new Error('Antwort ueberschreitet das Budget fuer den Parallelcheck.');
                    }
                }
                if (size > limit) throw new Error('Antwort der Quelle zu groß.');
                pieces.push(chunk);
            }
        } catch (error) {
            noteTemporary(error);
            throw error;
        }
        const headers = new Headers();
        for (const name of ['content-type', 'content-length']) {
            const value = response.headers.get(name);
            if (value) headers.set(name, value);
        }
        const body = size ? Buffer.concat(pieces) : null;
        if (body && cache) await saveResponse(cache, response, body);
        const result = new Response(body, { status: response.status, headers });
        if (probe && result.ok && size && method !== 'HEAD') probe.live = true;
        Object.defineProperty(result, 'url', { value: url.href });
        return result;
    }
    throw new Error('Zu viele HTTP-Weiterleitungen.');
}

function reply(res, body, type = 'text/plain; charset=utf-8', status = 200) {
    const bytes = Buffer.from(body);
    res.writeHead(status, { 'Content-Type': type, 'Content-Length': bytes.length, 'Cache-Control': 'no-store' });
    res.end(bytes);
}

let manifest;
try {
    if (!process.env.HAKUNEKO_WRITE_MANIFEST) manifest = JSON.parse(await readFile(path.join(service, 'connectors.json'), 'utf8'));
} catch (error) {
    if (error.code !== 'ENOENT') throw error;
}
const entries = manifest && isMainThread && !process.env.HAKUNEKO_TEST_PDF ?
    manifest : await initialize(fetchPublic, manifest);
if (process.env.HAKUNEKO_WRITE_MANIFEST) {
    await writeFile(process.env.HAKUNEKO_WRITE_MANIFEST, JSON.stringify(entries));
    console.log(entries.length, 'HakuNeko-Connectoren im Index.');
    process.exit(0);
}
if (isMainThread) console.log('Registrierte HakuNeko-Connectoren:', entries.length);
if (process.env.HAKUNEKO_TEST_PDF) {
    const png = Buffer.from(PNG.sync.write({ width: 2, height: 3, data: Buffer.alloc(24, 255) }));
    const pages = await makePDF([new Blob([png]), new Blob([png])], process.env.HAKUNEKO_TEST_PDF);
    if (pages !== 2) throw new Error('PDF-Probe hat nicht zwei Seiten.');
    process.exit(0);
}

function jobError(error) {
    if (error instanceof TypeError && /nodeType|querySelector|reading '(textContent|innerHTML)'/.test(error.message)) {
        console.warn('HakuNeko-Connector:', error.message);
        return 'Die Quelle liefert kein lesbares Format fuer diesen Connector.';
    }
    if (/\bstatus:\s*404\b|\bHTTP 404\b/i.test(error.message)) {
        return 'Quellen-Endpunkt nicht gefunden (HTTP 404).';
    }
    if (/\bstatus:\s*50[0234]\b|\bHTTP 50[0234]\b/i.test(error.message)) {
        return 'Webseite derzeit nicht erreichbar: Serverfehler.';
    }
    if (/This website does not provide a manga list/i.test(error.message)) {
        return 'Diese Quelle stellt keinen Titelkatalog bereit.';
    }
    return error.message;
}

function text(value) {
    return String(value).replace(/[\x00-\x1f\x7f]/g, ' ').slice(0, 320);
}
function displayText(value) {
    return text(transliterate(text(value), { unknown: '?' })).replace(/[^ -~]/g, '?');
}
function component(value) {
    return (String(value).replace(/[\x00-\x1f\x7f\\/:*?"<>|]/g, '_')
        .replace(/^[. ]+|[. ]+$/g, '').slice(0, 70) || 'Manga');
}
function list(result) {
    return 'OK\t' + result.total + (result.readingKey ? '\t' + result.readingKey : '') + '\n' +
        result.rows.map(row => text(row.id) + '\t' + displayText(row.label) +
            (row.status ? '\t' + Number(row.starred === true) + '\t' + row.status : row.starred ? '\t1' : '')).join('\n') + '\n';
}
async function store(chapter, prepare, progress) {
    const suffix = chapter.language ? ' [' + component(chapter.language) + ']' : '';
    const directory = path.join(library, component(chapter.manga.connector.label), component(chapter.manga.title));
    const destination = path.join(directory, component(component(chapter.title) + suffix) + '.pdf');
    try {
        await access(destination);
        return { existing: true, file: path.relative(library, destination) };
    } catch (error) {
        if (error.code !== 'ENOENT') throw error;
    }
    const { images, count, clear } = await prepare();
    await mkdir(directory, { recursive: true });
    const partial = path.join(directory, '.hakuneko-' + randomUUID() + '.tmp');
    try {
        progress('Seiten werden geladen', 0, count);
        await makePDF(images, partial, completed => progress('Seiten werden geladen', completed, count));
        progress('PDF wird gespeichert', count, count);
        await rename(partial, destination);
        await clear();
    } finally { await unlink(partial).catch(error => { if (error.code !== 'ENOENT') throw error; }); }
    return { existing: false, file: path.relative(library, destination) };
}

if (!isMainThread) {
    const probeLifetimes = new Map();
    const probeCooldowns = new Map();
    let globalTask, backgroundPage, titleList;
    parentPort.on('message', async ({ id, options }) => {
        try {
            if (options.action === 'cancel-titles') {
                if (titleList?.id === id) titleList.controller.abort();
                return;
            }
            if (options.action === 'cancel-read-ahead') {
                if (backgroundPage?.id === id) backgroundPage.controller.abort();
                return;
            }
            if (options.action === 'global-stop') {
                if (globalTask?.id === id) globalTask.controller.abort();
                return;
            }
            if (options.action === 'global-start') {
                globalTask?.controller.abort();
                clearGlobalManga();
                const controller = new AbortController();
                globalTask = { id, controller };
                const byId = new Map(entries.map(entry => [entry.id, entry]));
                const ordered = options.order.map(source => byId.get(source)).filter(Boolean);
                const signal = controller.signal;
                setMaxListeners(10, signal);
                await searchSources(ordered, options.query,
                    (entry, phrase) => globalContext.run({
                        signal: AbortSignal.any([signal, AbortSignal.timeout(14000)]), requests: 0,
                    }, () => searchGlobalSource(entry, phrase)),
                    signal, ({ rows, entry, ...status }) => {
                        if (globalTask?.id !== id) return;
                        parentPort.postMessage({ id, global: {
                            ...status, rows: rows.map(item => registerGlobalManga(entry, item)),
                        } });
                    });
                return;
            }
            if (options.action === 'probe-cooldowns') {
                for (const [origin, until] of options.entries) probeCooldowns.set(origin, until);
                return;
            }
            if (options.action === 'cancel-probe') {
                probeLifetimes.get(id)?.abort();
                return;
            }
            if (options.action === 'probe') {
                const lifetime = new AbortController();
                probeLifetimes.set(id, lifetime);
                const timeout = AbortSignal.timeout(options.large ? slowProbeLimit : fastProbeLimit);
                const state = { live: false, reachable: false, temporary: false, retryAfter: 0, bytes: 0,
                    signal: AbortSignal.any([lifetime.signal, timeout]), allowLarge: options.large === true,
                    cooldowns: probeCooldowns };
                try {
                    let ok = false;
                    try {
                        ok = await probeContext.run(state, () => probeCatalog(options.id, () => state.live));
                    } catch { /* Network and parser failures are classified by recorded evidence. */ }
                    const evidence = { ...state, ok, temporary: state.temporary || timeout.aborted };
                    parentPort.postMessage({ id, probeOutcome: sourceOutcome(evidence) });
                } finally {
                    lifetime.abort();
                    probeLifetimes.delete(id);
                }
                return;
            }
            const progress = (label, completed = 0, total = 0) =>
                parentPort.postMessage({ id, progress: { label, completed, total } });
            const ahead = options.action === 'read-ahead';
            const reading = ahead || options.action === 'read-open' || options.action === 'read-page';
            if (reading) {
                const controller = ahead ? new AbortController() : null;
                if (ahead) backgroundPage = { id, controller };
                const signal = controller?.signal;
                try {
                    const result = await onlineContext.run({ signal }, () =>
                        run(ahead ? { ...options, action: 'read-page', signal } : options, store, progress));
                    signal?.throwIfAborted();
                    parentPort.postMessage({ id, frame: result }, [result.pixels.buffer]);
                } finally {
                    if (backgroundPage?.id === id) backgroundPage = undefined;
                }
                return;
            }
            let result;
            if (options.action === 'titles') {
                const controller = new AbortController();
                titleList = { id, controller };
                const { signal } = controller;
                try {
                    result = await titleListContext.run(signal, () => run({ ...options, signal }, store, progress));
                } finally {
                    if (titleList?.id === id) titleList = undefined;
                }
            } else result = await run(options, store, progress);
            if (options.action === 'read-close') return;
            if (options.action === 'cover') {
                parentPort.postMessage({ id, cover: result });
            } else {
                let encoded;
                if (options.action === 'star-manga') {
                    encoded = 'STAR\t' + Number(result) + '\n';
                } else if (options.action === 'download') {
                    encoded = 'DONE\t' + (result.existing ? 'PDF bereits gespeichert: ' : '') +
                        displayText(result.file) + '\n';
                } else if (options.action === 'batch-download') {
                    const counts = { SAVED: 0, EXISTING: 0, FAILED: 0 };
                    const rows = result.map(({ title, status, error }) => {
                        counts[status]++;
                        const reason = status === 'FAILED' ? '\t' + displayText(
                            jobError(error instanceof Error ? error : new Error(String(error)))).slice(0, 160) : '';
                        return status + '\t' + displayText(title).slice(0, 120) + reason;
                    });
                    encoded = 'BATCH\t' + counts.SAVED + ' neu, ' + counts.EXISTING + ' vorhanden, ' +
                        counts.FAILED + ' fehlgeschlagen.\n' + rows.join('\n') + '\n';
                } else encoded = list(result);
                parentPort.postMessage({ id, result: encoded });
            }
        } catch (error) {
            parentPort.postMessage({ id, result: 'ERR\t' + displayText(jobError(error)) + '\n' });
        }
    });
} else {
    await startService();
}

async function startService() {
    const checks = sourceChecks(path.join(process.env.HAKUNEKO_CACHE ||
        '/mnt/us/kindlemanga/hakuneko-cache', 'source-check-v1.json'));
    await checks.load();
    const jobs = new Map();
    const sourceFavorites = favorites('sources');
    const sourceIds = new Set(entries.map(entry => entry.id));
    let busy = null, ahead = null;
    let activeRead = null;

    function discardAhead() {
        if (!ahead) return;
        const { jobId } = ahead;
        ahead = null;
        if (jobs.get(jobId)?.waiting) worker?.postMessage({ id: jobId, options: { action: 'cancel-read-ahead' } });
        jobs.delete(jobId);
    }
    let worker, scan, global;
    function createWorker() {
        return new Worker(new URL(import.meta.url), {
            resourceLimits: { maxOldGenerationSizeMb: 124 },
        });
    }
    function startWorker() {
        const nextWorker = createWorker();
        function fail(message) {
            if (worker !== nextWorker) return;
            console.error('HakuNeko-Hintergrundprozess:', message);
            discardAhead();
            activeRead = null;
            if (busy) {
                jobs.get(busy).result = 'ERR\tQuelle braucht zu viel Speicher oder wurde unterbrochen. Quelle erneut oeffnen.\n';
                busy = null;
            }
            if (global) {
                global.done = true;
                global.interrupted = true;
                global.rows.length = 0;
            }
            worker = undefined;
        }
        nextWorker.on('message', ({ id, result, progress, cover, frame, global: update }) => {
            if (global?.id === id) {
                if (update) {
                    const { rows, ...status } = update;
                    Object.assign(global, status);
                    global.rows.push(...rows);
                } else if (result) {
                    global.done = true;
                    global.interrupted = true;
                }
                return;
            }
            if (busy !== id && ahead?.jobId !== id) return;
            if (progress) {
                jobs.get(id).result = pending(id, progress.label, progress.completed, progress.total);
            } else {
                const job = jobs.get(id);
                job.waiting = false;
                if (frame) {
                    if (busy === id) activeRead = { token: frame.token, total: frame.total };
                    job.frame = frame.pixels;
                    job.result = ['FRAME', id, frame.token, frame.width, frame.height,
                        frame.index, frame.total].join('\t') + '\n';
                } else if (cover) {
                    for (const previous of jobs.values()) delete previous.cover;
                    job.cover = cover.pixels;
                    job.result = ['COVER', id, cover.width, cover.height].join('\t') + '\n';
                } else {
                    job.result = result || 'EMPTY\tKein Titelbild vorhanden.\n';
                }
                if (busy === id) busy = null;
            }
        });
        nextWorker.on('error', error => fail(error.message));
        nextWorker.on('exit', code => fail('Status ' + code));
        return nextWorker;
    }

    function pending(id, label, completed = 0, total = 0) {
        return ['WAIT', id, completed, total, displayText(label)].join('\t') + '\n';
    }

    function queue(options) {
        if (busy || scan) throw new Error('Ein Vorgang läuft bereits.');
        if ((options.action === 'read-page' || options.action === 'read-ahead') &&
            (options.id !== activeRead?.token || options.offset >= activeRead.total))
            throw new Error('Kapitel oder Seite bitte erneut oeffnen.');
        if (ahead && ahead.token === options.id && ahead.offset === options.offset) {
            const job = jobs.get(ahead.jobId);
            if (options.action === 'read-ahead') return job.result;
            if (options.action === 'read-page' && (job.waiting || job.frame)) {
                if (job.waiting) busy = ahead.jobId;
                ahead = null;
                return job.result;
            }
        }
        discardAhead();
        if (options.action === 'read-open') activeRead = null;
        for (const [id, job] of jobs) {
            if (job.expires < Date.now()) jobs.delete(id);
        }
        if (['read-open', 'read-page', 'read-ahead'].includes(options.action))
            for (const previous of jobs.values()) delete previous.frame;
        worker ||= startWorker();
        const id = randomUUID();
        const label = { 'read-open': 'Erste Seite wird geladen', 'read-page': 'Seite wird geladen', 'read-ahead': 'Seite wird geladen', 'favorite-manga': 'Favoriten werden geladen', 'star-manga': 'Favorit wird gespeichert', titles: 'Titelliste wird geladen', chapters: 'Kapitel werden geladen',
                        download: 'Seitenliste wird geladen', 'batch-download': 'Downloads werden vorbereitet', cover: 'Titelbild wird geladen' }[options.action];
        const job = { result: pending(id, label), expires: Date.now() + 1800000, waiting: true, action: options.action };
        jobs.set(id, job);
        if (options.action === 'read-ahead') ahead = { jobId: id, token: options.id, offset: options.offset };
        else busy = id;
        worker.postMessage({ id, options });
        return job.result;
    }

    function startScan(items) {
        if (busy || scan) throw new Error('Ein Vorgang läuft bereits.');
        if (!items.length) throw new Error('Keine Quellen für diese Filter.');
        discardAhead();
        activeRead = null;
        for (const [id, job] of jobs) {
            if (job.expires < Date.now()) jobs.delete(id);
        }
        const id = randomUUID();
        const controller = new AbortController();
        setMaxListeners(scanConcurrency, controller.signal);
        const job = { result: pending(id, 'Quellencheck startet', 0, items.length) };
        jobs.set(id, job);
        scan = { id, controller };
        const previousWorker = worker;
        worker = undefined;

        void (async () => {
            function probe(target, sourceId, signal, large = false) {
                signal.throwIfAborted();
                const token = randomUUID();
                return new Promise(resolve => {
                    let finished = false;
                    const timeout = () => sourceOutcome({ temporary: true });
                    const timer = setTimeout(() => finish(timeout(), true),
                        (large ? slowProbeLimit : fastProbeLimit) + 1500);
                    const message = ({ id, probeOutcome }) => {
                        if (id === token && probeOutcome) finish(probeOutcome);
                    };
                    const exit = () => finish(timeout());
                    const abort = () => finish(timeout(), true);
                    function finish(result, cancel = false) {
                        if (finished) return;
                        finished = true;
                        clearTimeout(timer);
                        target.off('message', message);
                        target.off('exit', exit);
                        signal.removeEventListener('abort', abort);
                        if (cancel) target.postMessage({ id: token, options: { action: 'cancel-probe' } });
                        resolve(result);
                    }
                    target.on('message', message);
                    target.once('exit', exit);
                    signal.addEventListener('abort', abort, { once: true });
                    if (target.threadId === -1) finish(timeout());
                    else target.postMessage({ id: token, options: { action: 'probe', id: sourceId, large } });
                });
            }
            let result;
            try {
                if (previousWorker) await previousWorker.terminate();
                const tested = new Map();
                const cooldowns = new Map();
                // One worker multiplexes the network operations. Periodically
                // recycle it to bound the imported connector modules on Kindle.
                const blockSize = scanConcurrency + 25;
                for (let offset = 0; offset < items.length; offset += blockSize) {
                    controller.signal.throwIfAborted();
                    const target = createWorker();
                    target.setMaxListeners(scanConcurrency + 2);
                    let workerError;
                    target.on('error', error => { workerError = error; });
                    try {
                        const itemsInBlock = items.slice(offset, offset + blockSize);
                        for (const [origin, until] of cooldowns) {
                            if (until <= Date.now()) cooldowns.delete(origin);
                        }
                        target.on('message', ({ cooldown }) => {
                            if (cooldown) cooldowns.set(...cooldown);
                        });
                        target.postMessage({ options: { action: 'probe-cooldowns', entries: [...cooldowns] } });
                        let deferred = 0;
                        const block = await scanSources(itemsInBlock,
                            async (sourceId, signal) => {
                                const outcome = await probe(target, sourceId, signal);
                                if (outcome.retry) deferred++;
                                return outcome;
                            }, controller.signal,
                            (done, _total, active) => {
                                job.result = pending(id, active + ' Quellen werden geprueft',
                                    offset + Math.max(0, done - deferred), items.length);
                            });
                        await finishSourceRetries(block,
                            (sourceId, signal) => probe(target, sourceId, signal, true), controller.signal,
                            (reason, done) => {
                                const label = reason === 'large' ? 'Grosser Katalog wird einzeln geprueft' :
                                    reason === 'temporary' ? 'Voruebergehend gestoerte Quelle erneut pruefen' :
                                    'Quellencheck laeuft';
                                job.result = pending(id, label, offset + done, items.length);
                            });
                        controller.signal.throwIfAborted();
                        if (workerError || target.threadId === -1)
                            throw new Error('Quellencheck unterbrochen. Bitte erneut pruefen.', { cause: workerError });
                        for (const [sourceId, outcome] of block) tested.set(sourceId, outcome.state);
                    } finally { await target.terminate(); }
                }
                scan.finishing = true;
                job.result = pending(id, 'Ergebnis wird gespeichert', items.length, items.length);
                await checks.save(tested);
                const counts = { catalog: 0, reachable: 0, temporary: 0, unavailable: 0 };
                for (const state of tested.values()) counts[state]++;
                result = 'CHECKED\t' + counts.catalog + ' OK / ' + counts.reachable + ' erreichbar / ' +
                    counts.temporary + ' temporaer / ' + counts.unavailable + ' ohne Antwort\n';
            } catch (error) {
                result = controller.signal.aborted ? 'CANCELLED\tAbgebrochen\n' :
                    'ERR\t' + displayText(error.message) + '\n';
            } finally {
                scan = undefined;
                job.expires = Date.now() + 1800000;
                job.result = result;
            }
        })().catch(error => {
            scan = undefined;
            job.expires = Date.now() + 1800000;
            job.result = 'ERR\t' + displayText(error.message) + '\n';
        });
        return job.result;
    }

    function globalPage(offset) {
        const result = global;
        const rows = result.rows.slice(offset, offset + 8);
        return ['GLOBAL', result.rows.length, Number(result.done), result.searched,
            result.failed, result.skipped, result.total, Number(result.truncated),
            Number(result.interrupted)].join('\t') + '\n' +
            rows.map(row => [text(row.id), displayText(row.label), displayText(row.source)].join('\t')).join('\n') + '\n';
    }

    async function globalSearch(query) {
        if (busy || scan) throw new Error('Ein Vorgang laeuft bereits.');
        if (query.trim().length < 2) throw new Error('Mindestens zwei Zeichen eingeben.');
        const saved = await sourceFavorites.list(true);
        if (global && !global.done) worker?.postMessage({ id: global.id, options: { action: 'global-stop' } });
        const order = entries.map((entry, index) => ({ entry, index, rank:
            (saved.has(entry.id) ? 8 : 0) + (checks.passed(entry.id) ? 4 : 0) +
            (entry.titleSearch || entry.id === 'mangadex' ? 2 : 0)
        })).sort((a, b) => b.rank - a.rank || a.index - b.index).map(row => row.entry.id);
        worker ||= startWorker();
        const id = randomUUID();
        global = { id, rows: [], done: false, searched: 0, failed: 0, skipped: 0,
            total: entries.length, truncated: false, interrupted: false };
        worker.postMessage({ id, options: { action: 'global-start', order, query } });
        return globalPage(0);
    }

    function sourcePage(items, offset) {
        return list({ total: items.length, rows: items.slice(offset, offset + 8) });
    }

    const api = http.createServer(async (req, res) => {
        if (req.socket.remoteAddress !== '127.0.0.1' || !['GET', 'POST'].includes(req.method)) {
            return reply(res, 'ERR\tNur lokale Kindle-Verbindungen sind zugelassen.\n', 'text/plain', 403);
        }
        try {
            const url = new URL(req.url, 'http://localhost');
            const action = url.pathname.slice(1);
            const id = url.searchParams.get('id') || '';
            const offset = Number(url.searchParams.get('offset') || 0);
            const query = url.searchParams.get('q') || '';
            if (!Number.isSafeInteger(offset) || offset < 0 || offset > 100000 || id.length > (action === 'batch-download' ? 399 : 200) || query.length > 100) {
                throw new Error('Ungültige Eingabe.');
            }
            if (action === 'health') return reply(res, 'OK\t' + entries.length + '\n');
            if (action === 'read-image') {
                const frame = jobs.get(id)?.frame;
                if (!frame) return reply(res, '', 'text/plain', 404);
                res.writeHead(200, { 'Content-Type': 'application/octet-stream',
                    'Content-Length': frame.length, 'Cache-Control': 'no-store' });
                return res.end(frame);
            }
            if (action === 'read-close' || action === 'read-ahead-cancel') {
                if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko' || busy || scan)
                    throw new Error('Lesesitzung kann gerade nicht geschlossen werden.');
                if (id === activeRead?.token) {
                    discardAhead();
                    if (action === 'read-close') {
                        activeRead = null;
                        for (const previous of jobs.values()) delete previous.frame;
                        worker?.postMessage({ options: { action } });
                    }
                }
                return reply(res, 'OK\t0\n');
            }
            if (action === 'cover-image') {
                const cover = jobs.get(id)?.cover;
                if (!cover) return reply(res, '', 'text/plain', 404);
                return reply(res, cover, 'application/octet-stream');
            }
            if (action === 'cancel-titles') {
                if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko' ||
                    jobs.get(id)?.action !== 'titles')
                    throw new Error('Titelliste kann nicht abgebrochen werden.');
                if (busy === id) {
                    busy = null;
                    worker?.postMessage({ id, options: { action } });
                }
                jobs.delete(id); // Late replies cannot replace the restored UI.
                return reply(res, 'OK\t0\n');
            }
            if (action === 'status') return reply(res, jobs.get(id)?.result || 'ERR\tVorgang nicht gefunden.\n');
            if (action === 'global-start' || action === 'global-stop') {
                if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko')
                    throw new Error('Titelsuche erfordert die Kindle-App.');
                if (action === 'global-start') return reply(res, await globalSearch(query));
                if (!global) throw new Error('Keine Titelsuche vorhanden.');
                if (!global.done) {
                    global.interrupted = true;
                    worker?.postMessage({ id: global.id, options: { action: 'global-stop' } });
                }
                return reply(res, globalPage(offset));
            }
            if (action === 'global-page') {
                if (!global) throw new Error('Keine Titelsuche vorhanden.');
                return reply(res, globalPage(offset));
            }
            if (action === 'scan-cancel') {
                if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko')
                    throw new Error('Quellencheck erfordert die Kindle-App.');
                if (scan?.id === id && !scan.finishing) scan.controller.abort();
                return reply(res, jobs.get(id)?.result || 'ERR\tQuellencheck nicht gefunden.\n');
            }
            if (action === 'star-source') {
                if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko')
                    throw new Error('Favoriten erfordern die Kindle-App.');
                if (!sourceIds.has(id)) throw new Error('Unbekannte Quelle.');
                return reply(res, 'STAR\t' + Number(await sourceFavorites.toggle(id)) + '\n');
            }
            if (action === 'sources' || action === 'scan-start') {
                const language = url.searchParams.get('language') || '';
                const media = url.searchParams.get('media') || '';
                const matching = id === 'favorites' ? entries : matchSources(entries, query, language, media, displayText);
                if (action === 'scan-start') {
                    if (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko')
                        throw new Error('Quellencheck erfordert die Kindle-App.');
                    return reply(res, startScan(matching));
                }
                const saved = await sourceFavorites.list(id === 'favorites');
                const visible = id === 'checked' ? matching.filter(entry => checks.passed(entry.id)) :
                    id === 'favorites' ? matching.filter(entry => saved.has(entry.id)) : matching;
                const rows = visible.slice(offset, offset + 8)
                    .map(entry => ({ ...entry, starred: saved.has(entry.id), status: checks.status(entry.id) }));
                return reply(res, list({ total: visible.length, rows }));
            }
            if (action === 'source-filters') {
                return reply(res, sourcePage(sourceFilterOptions(entries, id), offset));
            }
            if (['download', 'batch-download', 'star-manga', 'read-open', 'read-page', 'read-ahead'].includes(action) && (req.method !== 'POST' || req.headers['x-kindle-client'] !== 'hakuneko')) {
                throw new Error('Diese Aktion erfordert die Kindle-App.');
            }
            if (['titles', 'chapters', 'download', 'batch-download', 'cover', 'favorite-manga', 'star-manga', 'read-open', 'read-page', 'read-ahead'].includes(action)) return reply(res, queue({ action, id, offset, query }));
            throw new Error('Unbekannte Aktion.');
        } catch (error) { reply(res, 'ERR\t' + displayText(error.message) + '\n'); }
    });
    api.listen(port, '127.0.0.1', async () => {
        console.log('Lokaler HakuNeko-Dienst bereit auf Port', port);
        if (process.env.HAKUNEKO_READY) await writeFile(process.env.HAKUNEKO_READY, 'ready\n');
    });
}
