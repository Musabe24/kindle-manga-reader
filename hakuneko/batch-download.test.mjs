import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdir, mkdtemp, readFile, readdir, rm, symlink, writeFile } from 'node:fs/promises';
import { once } from 'node:events';
import net from 'node:net';
import path from 'node:path';
import { tmpdir } from 'node:os';
import { setTimeout as sleep } from 'node:timers/promises';
import { build } from 'esbuild';
import { PNG } from 'pngjs';

test('batch downloads across pages skip a local PDF and continue after a failed chapter', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-batch-'));
    const vendor = process.env.HAKUNEKO_VENDOR || path.resolve('build/dist/hakuneko-service/vendor');
    let child;
    try {
        const connectorDir = path.join(dir, 'vendor/mjs/connectors');
        await mkdir(connectorDir, { recursive: true });
        await symlink(path.join(vendor, 'mjs/engine'), path.join(dir, 'vendor/mjs/engine'));
        await symlink(path.join(vendor, 'js'), path.join(dir, 'vendor/js'));
        const png = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 255) });
        await writeFile(path.join(connectorDir, 'Fixture.mjs'), `
            export default class Fixture {
                id = 'fixture';
                label = 'Fixture';
                _getMangaList(done) { done(null, [{ id: 'm', title: 'Series' }, { id: 'n', title: 'Series B' }]); }
                _getChapterList(_series, done) {
                    done(null, Array.from({ length: 10 }, (_, id) => ({ id, title: id === 3
                        ? 'Chapter 3' + String.fromCharCode(9, 10) + 'SAVED' + 'x'.repeat(240)
                        : 'Chapter ' + id })));
                }
                _getPageList(_series, chapter, done) {
                    if (chapter.id === 0) throw new Error('Already stored chapter must not fetch pages');
                    if (chapter.id === 1) throw new Error('Fixture failure');
                    if (chapter.id === 2) return done(null, [
                        'data:image/png;base64,${png.toString('base64')}',
                        'data:image/png;base64,${png.toString('base64')}',
                        'data:text/plain,not-an-image',
                    ]);
                    if (chapter.id === 3) throw new Error('Failure' + String.fromCharCode(9, 10) + 'FAILED' + 'x'.repeat(240));
                    if (chapter.id === 8) return setTimeout(() => done(null,
                        ['data:image/png;base64,${png.toString('base64')}']), 250);
                    done(null, ['data:image/png;base64,${png.toString('base64')}']);
                }
            }
        `);
        await writeFile(path.join(dir, 'connectors.json'), JSON.stringify(
            [{ id: 'fixture', label: 'Fixture', file: 'Fixture.mjs' }]));
        const script = path.join(dir, 'server.mjs');
        await build({
            entryPoints: [path.resolve('hakuneko/server.mjs')], outfile: script,
            bundle: true, platform: 'node', format: 'esm', target: 'node22', external: ['canvas'],
            banner: { js: "import { createRequire as createBundleRequire } from 'node:module'; const require = createBundleRequire(import.meta.url);" },
        });
        const socket = net.createServer();
        await new Promise(resolve => socket.listen(0, '127.0.0.1', resolve));
        const { port } = socket.address();
        await new Promise(resolve => socket.close(resolve));
        const library = path.join(dir, 'library');
        const seriesDir = path.join(library, 'Fixture/Series');
        await mkdir(seriesDir, { recursive: true });
        await writeFile(path.join(seriesDir, 'Chapter 0.pdf'), 'Existing fixture');
        child = spawn(process.execPath, [script], { env: { ...process.env, HAKUNEKO_VENDOR: path.join(dir, 'vendor'),
            KINDLE_LIBRARY: library, HAKUNEKO_FAVORITES_DIR: path.join(dir, 'favorites'), HAKUNEKO_CACHE: path.join(dir, 'cache'), KINDLE_HAKUNEKO_PORT: String(port) } });
        let log = '';
        child.stdout.on('data', data => { log += data; });
        child.stderr.on('data', data => { log += data; });
        const request = async (endpoint, params = {}, method = 'GET') => {
            const response = await fetch('http://127.0.0.1:' + port + '/' + endpoint + '?' + new URLSearchParams(params),
                { method, headers: { 'X-Kindle-Client': 'hakuneko' }, signal: AbortSignal.timeout(3000) });
            return response.text();
        };
        let ready = false;
        for (let i = 0; i < 80 && !ready; i++) {
            ready = await request('health').then(() => true, () => false);
            if (!ready) await sleep(50);
        }
        assert.ok(ready, log);
        async function action(endpoint, params, method, onWait = () => {}) {
            let response = await request(endpoint, params, method);
            const id = response.split('\t')[1];
            for (let i = 0; i < 100 && response.startsWith('WAIT\t'); i++) {
                onWait(response);
                await sleep(50);
                response = await request('status', { id });
            }
            return response;
        }
        const tokens = response => response.trim().split('\n').slice(1).map(row => row.split('\t')[0]);
        const [series, other] = tokens(await action('titles', { id: 'fixture' }));
        assert.match(await request('star-source', { id: 'fixture' }), /^ERR\t/);
        assert.equal(await request('star-source', { id: 'fixture' }, 'POST'), 'STAR\t1\n');
        assert.equal(await request('sources', { id: 'favorites', q: 'nomatch', language: 'german' }), 'OK\t1\nfixture\tFixture\t1\n');
        assert.match(await request('star-manga', { id: series }), /^ERR\t/);
        assert.equal(await action('star-manga', { id: series }, 'POST'), 'STAR\t1\n');
        const favorite = await action('favorite-manga');
        assert.match(favorite, /^OK\t1\n\d+\tFixture: Series\t1\n$/);
        const [fromFavorite] = tokens(favorite);
        assert.equal(tokens(await action('chapters', { id: fromFavorite })).length, 8);
        assert.equal(await action('star-manga', { id: fromFavorite }, 'POST'), 'STAR\t0\n');
        assert.equal(await action('favorite-manga'), 'OK\t0\n\n');
        assert.equal(await request('star-source', { id: 'fixture' }, 'POST'), 'STAR\t0\n');
        assert.equal(await request('sources', { id: 'favorites' }), 'OK\t0\n\n');
        const page1 = tokens(await action('chapters', { id: series }));
        const page2 = tokens(await action('chapters', { id: series, offset: '8' }));
        assert.deepEqual(tokens(await action('chapters', { id: series })), page1);
        assert.equal(page1.length, 8);
        assert.equal(page2.length, 2);
        assert.match(await request('read-open', { id: page1[2] }), /^ERR\t/);
        const firstFrame = (await action('read-open', { id: page1[2] }, 'POST')).trim().split('\t');
        assert.equal(firstFrame[0], 'FRAME');
        assert.deepEqual(firstFrame.slice(3).map(Number), [3, 4, 0, 3]);
        const bitmap = await fetch('http://127.0.0.1:' + port + '/read-image?id=' + firstFrame[1]);
        assert.equal(bitmap.status, 200);
        assert.equal((await bitmap.arrayBuffer()).byteLength, 3 * 4);
        const session = firstFrame[2];
        assert.match(await action('read-page', { id: 'foreign', offset: '1' }, 'POST'), /^ERR\t/);
        const secondFrame = (await action('read-page', { id: session, offset: '1' }, 'POST')).trim().split('\t');
        assert.equal(secondFrame[0], 'FRAME');
        assert.deepEqual(secondFrame.slice(3).map(Number), [3, 4, 1, 3]);
        assert.match(await action('read-page', { id: session, offset: '2' }, 'POST'), /^ERR\t/);
        assert.match(await action('read-page', { id: session, offset: '0' }, 'POST'), /^FRAME\t/);
        assert.equal(await request('read-close', { id: session }, 'POST'), 'OK\t0\n');
        assert.match(await action('read-page', { id: session, offset: '1' }, 'POST'), /^ERR\t/);
        assert.deepEqual(await readdir(seriesDir), ['Chapter 0.pdf']);
        const id = [page1[0], page1[1], page1[3], page2[0]].join(',');
        assert.match(await request('batch-download', { id }), /^ERR\t/);
        const progress = [];
        const result = await action('batch-download', { id }, 'POST', status => progress.push(status));
        assert.ok(progress.some(status => status.includes('4/4: Chapter 8')), progress.join(''));
        const [header, first, second, third, fourth] = result.trimEnd().split('\n');
        assert.equal(header, 'BATCH\t1 neu, 1 vorhanden, 2 fehlgeschlagen.');
        assert.equal(first, 'EXISTING\tChapter 0');
        assert.equal(second, 'FAILED\tChapter 1\tFixture failure');
        assert.equal(fourth, 'SAVED\tChapter 8');
        assert.equal(result.trimEnd().split('\n').length, 5);
        const [status, title, reason] = third.split('\t');
        assert.equal(status, 'FAILED');
        assert.match(title, /^Chapter 3  SAVEDx+$/);
        assert.match(reason, /^Failure  FAILEDx+$/);
        assert.equal(title.length, 120);
        assert.equal(reason.length, 160);
        assert.equal(await readFile(path.join(seriesDir, 'Chapter 0.pdf'), 'utf8'), 'Existing fixture');
        assert.match(await readFile(path.join(seriesDir, 'Chapter 8.pdf'), 'utf8'), /^%PDF/);
        assert.deepEqual((await readdir(seriesDir)).sort(), ['Chapter 0.pdf', 'Chapter 8.pdf']);
        assert.match(await action('download', { id: page2[1] }, 'POST'), /^DONE\tFixture\/Series\/Chapter 9/);
        await action('chapters', { id: other });
        assert.match(await action('batch-download', { id }, 'POST'), /^ERR\tKapitelliste erneut oeffnen/);
    } finally {
        if (child && child.exitCode === null && child.signalCode === null) {
            const exited = once(child, 'exit');
            child.kill();
            await exited;
        }
        await rm(dir, { recursive: true, force: true });
    }
});
