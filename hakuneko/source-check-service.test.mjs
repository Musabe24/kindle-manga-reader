import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { cp, mkdir, mkdtemp, readdir, readFile, rm, symlink, writeFile } from 'node:fs/promises';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { setTimeout as delay } from 'node:timers/promises';

test('local source check serves separate catalog, site, temporary, and unavailable states', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-scan-service-'));
    const app = path.join(dir, 'service');
    const base = path.dirname(fileURLToPath(import.meta.url));
    const vendor = path.join(dir, 'vendor');
    const connectors = path.join(vendor, 'mjs/connectors');
    const log = path.join(dir, 'fetch.log');
    const originalVendor = process.env.HAKUNEKO_VENDOR || path.resolve('build/dist/hakuneko-service/vendor');
    let child, diagnostics = '';
    try {
        await mkdir(path.join(app, 'node_modules/undici'), { recursive: true });
        await mkdir(connectors, { recursive: true });
        await symlink(path.join(originalVendor, 'mjs/engine'), path.join(vendor, 'mjs/engine'));
        await symlink(path.join(originalVendor, 'js'), path.join(vendor, 'js'));
        for (const file of await readdir(base)) {
            if (!file.endsWith('.mjs') || file.endsWith('.test.mjs')) continue;
            if (file === 'server.mjs') await cp(path.join(base, file), path.join(app, file));
            else await symlink(path.join(base, file), path.join(app, file));
        }
        // Only this isolated copy uses a fake outbound transport. The actual
        // local server, worker and engine remain in the request path.
        for (const dependency of ['pngjs', 'transliteration']) {
            await symlink(path.join(base, 'node_modules', dependency), path.join(app, 'node_modules', dependency));
        }
        const undici = path.join(app, 'node_modules/undici');
        await writeFile(path.join(undici, 'package.json'), '{"type":"module","exports":"./index.js"}');
        await writeFile(path.join(undici, 'index.js'), `
            import { appendFile } from 'node:fs/promises';
            export class Agent {}
            const counters = new Map();
            export async function fetch(url) {
                const id = url.hostname.split('.')[0];
                const attempt = (counters.get(id) || 0) + 1;
                counters.set(id, attempt);
                await appendFile(${JSON.stringify(log)}, id + ' ' + Date.now() + '\\n');
                if (id === 'missing') throw Object.assign(new Error('DNS unavailable'), { code: 'ENOTFOUND' });
                if (id === 'limited') return new Response('Later', { status: 429, headers: { 'Retry-After': '60' } });
                if (id === 'retry' && attempt === 1)
                    return new Response('Later', { status: 429, headers: { 'Retry-After': '1' } });
                return Response.json(id === 'webonly' ? [] : [{ id: 'm', title: 'Manga' }]);
            }
        `);
        const ids = ['catalog', 'webonly', 'limited', 'missing', 'retry'];
        for (const id of ids) {
            await writeFile(path.join(connectors, id + '.mjs'), `
                export default class {
                    id = ${JSON.stringify(id)}; label = this.id;
                    _getMangaList(done) {
                        fetch('https://' + this.id + '.invalid/').then(res => res.json())
                            .then(rows => done(null, rows), error => done(error));
                    }
                }
            `);
        }
        const reservation = createServer().listen(0, '127.0.0.1');
        await once(reservation, 'listening');
        const port = reservation.address().port;
        await new Promise(resolve => reservation.close(resolve));
        const ready = path.join(dir, 'ready');
        child = spawn(process.execPath, [path.join(app, 'server.mjs')], {
            env: { ...process.env, HAKUNEKO_VENDOR: vendor, HAKUNEKO_CACHE: path.join(dir, 'cache'),
                HAKUNEKO_FAVORITES_DIR: path.join(dir, 'favorites'), HAKUNEKO_READY: ready,
                KINDLE_LIBRARY: path.join(dir, 'library'), KINDLE_HAKUNEKO_PORT: String(port) },
            stdio: ['ignore', 'ignore', 'pipe'],
        });
        child.stderr.on('data', data => { diagnostics += data; });
        const request = async (action, id = '', post = false) => (await (await fetch(
            `http://127.0.0.1:${port}/${action}?${new URLSearchParams({ id })}`,
            { method: post ? 'POST' : 'GET', headers: { 'X-Kindle-Client': 'hakuneko' },
                signal: AbortSignal.timeout(2000) })).text()).trim();

        for (let retry = 0; ; retry++) {
            await delay(30);
            if (await readFile(ready).catch(() => null)) break;
            assert.ok(retry < 150 && child.exitCode === null, diagnostics);
        }
        let status = await request('scan-start', '', true);
        assert.match(status, /^WAIT\t/);
        const job = status.split('\t')[1];
        for (let retry = 0; status.startsWith('WAIT\t') && retry < 220; retry++) {
            await delay(25);
            status = await request('status', job);
        }
        assert.equal(status, 'CHECKED\t2 OK / 1 erreichbar / 1 temporaer / 1 ohne Antwort', diagnostics);
        const listing = await request('sources');
        assert.equal(listing, 'OK\t5\ncatalog\tcatalog\t0\tcatalog\nlimited\tlimited\t0\ttemporary\n' +
            'missing\tmissing\t0\tunavailable\nretry\tretry\t0\tcatalog\nwebonly\twebonly\t0\treachable');
        assert.equal(await request('sources', 'checked'), 'OK\t2\ncatalog\tcatalog\t0\tcatalog\nretry\tretry\t0\tcatalog');
        const hits = (await readFile(log, 'utf8')).trim().split('\n').map(line => line.split(' '));
        assert.equal(hits.filter(([id]) => id === 'limited').length, 1, 'long Retry-After must not be retried');
        const recovered = hits.filter(([id]) => id === 'retry');
        assert.equal(recovered.length, 2, 'one targeted retry');
        assert.ok(Number(recovered[1][1]) - Number(recovered[0][1]) >= 1000, 'retry respects Retry-After');
    } finally {
        if (child && child.exitCode === null && child.signalCode === null) {
            child.kill();
            await once(child, 'exit');
        }
        await rm(dir, { recursive: true, force: true });
    }
});
