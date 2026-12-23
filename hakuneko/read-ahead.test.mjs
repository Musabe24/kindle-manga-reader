import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdir, mkdtemp, readFile, rm, symlink, writeFile } from 'node:fs/promises';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { PNG } from 'pngjs';

test('reader service cancels catalogs and manages speculative page jobs', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-read-ahead-'));
    const vendor = path.join(dir, 'vendor');
    const connectors = path.join(vendor, 'mjs/connectors');
    const log = path.join(dir, 'image-log');
    const cache = path.join(dir, 'cache');
    const originalVendor = process.env.HAKUNEKO_VENDOR || path.resolve('build/dist/hakuneko-service/vendor');
    let child, diagnostics = '';
    try {
        await mkdir(connectors, { recursive: true });
        await symlink(path.join(originalVendor, 'mjs/engine'), path.join(vendor, 'mjs/engine'));
        await symlink(path.join(originalVendor, 'js'), path.join(vendor, 'js'));
        const png = new PNG({ width: 4, height: 8 });
        png.data.fill(255);
        const image = PNG.sync.write(png).toString('base64');
        await writeFile(path.join(connectors, 'ReadAheadFixture.mjs'), `
            import { appendFile } from 'node:fs/promises';
            export default class {
                id = 'readaheadfixture'; label = 'Fixture'; tags = ['manga'];
                config = { throttle: { value: 700 } };
                _getMangaList(done) { done(null, [{ id: 'm', title: 'Manga' }]); }
                _getChapterList(manga, done) { done(null, [{ id: 'c', title: 'Kapitel' }]); }
                _getPageList(manga, chapter, done) {
                    done(null, Array.from({ length: 5 }, (_, i) => 'connector://readaheadfixture/page/' + i));
                }
                async handleConnectorURI(url) {
                    await appendFile(${JSON.stringify(log)}, url.pathname.at(-1) + '\\n');
                    return { mimeType: 'image/png', data: Buffer.from(${JSON.stringify(image)}, 'base64') };
                }
            }
        `);
        const titleLog = path.join(dir, 'title-log');
        await writeFile(path.join(connectors, 'CancelFixture.mjs'), `
            import { appendFileSync, readFileSync } from 'node:fs';
            export default class {
                id = 'cancelfixture'; label = 'Cancel Fixture';
                _getMangaList(done) {
                    const log = ${JSON.stringify(titleLog)};
                    appendFileSync(log, 'start');
                    if (readFileSync(log, 'utf8') === 'start') {
                        // This callback eventually returns independently of HTTP cancellation.
                        setTimeout(() => done(null, [{ id: 'old', title: 'Old result' }]), 650);
                    } else done(null, [{ id: 'new', title: 'Fresh result' }]);
                }
            }
        `);
        const reservation = createServer().listen(0, '127.0.0.1');
        await once(reservation, 'listening');
        const port = reservation.address().port;
        await new Promise(resolve => reservation.close(resolve));
        child = spawn(process.execPath, ['hakuneko/server.mjs'], {
            env: { ...process.env, HAKUNEKO_VENDOR: vendor, HAKUNEKO_CACHE: cache,
                HAKUNEKO_FAVORITES_DIR: path.join(dir, 'favorites'), HAKUNEKO_READY: path.join(dir, 'ready'),
                KINDLE_LIBRARY: path.join(dir, 'library'), KINDLE_HAKUNEKO_PORT: String(port) },
            stdio: ['ignore', 'pipe', 'pipe'],
        });
        child.stderr.on('data', data => { diagnostics += data; });
        const call = (action, id = '', offset = 0, post = false) => fetch(
            `http://127.0.0.1:${port}/${action}?${new URLSearchParams({ id, offset })}`,
            { method: post ? 'POST' : 'GET', headers: { 'X-Kindle-Client': 'hakuneko' },
                signal: AbortSignal.timeout(2000) });
        const request = async (...args) => (await (await call(...args)).text()).trim();
        const ready = async line => {
            const id = line.split('\t')[1];
            for (let retry = 0; line.startsWith('WAIT\t') && retry < 160; retry++) {
                await delay(25);
                line = await request('status', id);
            }
            return line.split('\t');
        };
        for (let retry = 0; ; retry++) {
            await delay(30);
            if (await readFile(path.join(dir, 'ready')).catch(() => null)) break;
            assert.ok(retry < 150 && child.exitCode === null, diagnostics);
        }
        const titles = await ready(await request('titles', 'readaheadfixture'));
        const old = await request('titles', 'cancelfixture');
        const oldId = old.split('\t')[1];
        for (let retry = 0; !(await readFile(titleLog).catch(() => null)); retry++) {
            assert.ok(retry < 80, diagnostics);
            await delay(15);
        }
        assert.match(await request('cancel-titles', oldId), /^ERR/); // Only the app can cancel.
        assert.match(await request('cancel-titles', oldId, 0, true), /^OK/);
        const fresh = await ready(await request('titles', 'cancelfixture'));
        assert.match(fresh.join('\t'), /Fresh result/);
        await delay(700);
        assert.match(await request('status', oldId), /^ERR/); // Late completion stays discarded.
        assert.match((await ready(await request('titles', 'cancelfixture'))).join('\t'), /Fresh result/);
        const chapters = await ready(await request('chapters', titles.join('\t').split('\n')[1].split('\t')[0]));
        const chapter = chapters.join('\t').split('\n')[1].split('\t')[0];
        const frame = await ready(await request('read-open', chapter, 0, true));
        assert.equal(frame[0], 'FRAME', frame.join('\t') + diagnostics);
        const token = frame[2];
        assert.equal(frame[5], '0');

        // Tap before the speculative throttle delay elapses: same job, one fetch.
        const first = await request('read-ahead', token, 1, true);
        const promoted = await request('read-page', token, 1, true);
        assert.equal(promoted.split('\t')[1], first.split('\t')[1]);
        assert.equal((await ready(promoted))[5], '1');

        const second = await ready(await request('read-ahead', token, 2, true));
        assert.equal(second[5], '2');
        assert.equal((await request('read-page', token, 2, true)).split('\t')[1], second[1]);
        assert.equal((await (await call('read-image', second[1])).arrayBuffer()).byteLength, 32);

        // Start a nearby speculative page, but jump elsewhere before its fetch.
        const stale = await request('read-ahead', token, 3, true);
        assert.match(stale, /^WAIT\t/);
        const jump = await ready(await request('read-page', token, 4, true));
        assert.equal(jump[5], '4');
        assert.equal((await call('read-image', stale.split('\t')[1])).status, 404);

        const closing = await request('read-ahead', token, 3, true);
        assert.match(await request('read-close', token, 0, true), /^OK/);
        assert.match(await request('read-page', token, 3, true), /^ERR/);
        await delay(750);
        assert.equal((await call('read-image', closing.split('\t')[1])).status, 404);
        assert.deepEqual((await readFile(log, 'utf8')).trim().split('\n'), ['0', '1', '2', '4']);
    } finally {
        if (child && child.exitCode === null && child.signalCode === null) {
            child.kill();
            await once(child, 'exit');
        }
        await rm(dir, { recursive: true, force: true });
    }
});
