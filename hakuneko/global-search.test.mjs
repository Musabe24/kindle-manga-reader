import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdir, mkdtemp, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { searchSources } from './global-search.mjs';

test('global scan streams partial results, limits concurrency and separates failures and skips', async () => {
    const ids = ['early', 'error', 'skip', ...Array.from({ length: 10 }, (_, n) => 'source' + n)];
    const controller = new AbortController();
    const updates = [];
    let active = 0, peak = 0;
    await searchSources(ids.map(id => ({ id })), 'One-Piece', async ({ id }) => {
        peak = Math.max(peak, ++active);
        try {
            await new Promise(resolve => setTimeout(resolve, id === 'early' ? 1 : 8));
            if (id === 'error') throw Error('HTTP 429');
            if (id === 'skip') return null;
            return [{ title: ' unrelated ' }, { title: 'One Piece anthology' },
                { title: 'One Piece', aliases: ['ワンピース'] }];
        } finally { active--; }
    }, controller.signal, update => updates.push(update));
    assert.equal(peak, 5);
    assert.deepEqual(updates[0].rows.map(row => row.title), ['One Piece']);
    const titles = updates.flatMap(update => update.rows.map(row => row.title));
    assert.deepEqual(titles.slice(0, 11), Array(11).fill('One Piece'));
    assert.deepEqual(titles.slice(11), Array(11).fill('One Piece anthology'));
    assert.equal(updates[0].done, false);
    assert.deepEqual(updates.at(-1), { searched: 11, failed: 1, skipped: 1, total: 13,
        rows: [], truncated: false, done: true });
});

test('global scan cancellation prevents late hits', async () => {
    const controller = new AbortController();
    const updates = [];
    let calls = 0;
    await searchSources(Array.from({ length: 10 }, () => ({})), 'Manga', async () => {
        calls++;
        controller.abort();
        return [{ title: 'Manga' }];
    }, controller.signal, update => updates.push(update));
    assert.equal(calls, 1);
    assert.equal(updates.length, 1);
    assert.equal(updates[0].searched, 0);
});

test('global source lookup uses direct search or an existing catalogue and opens the actual chapters', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-global-test-'));
    const currentVendor = process.env.HAKUNEKO_VENDOR || path.resolve('build/dist/hakuneko-service/vendor');
    try {
        const vendor = path.join(dir, 'vendor');
        const connectors = path.join(vendor, 'mjs/connectors');
        await mkdir(connectors, { recursive: true });
        await symlink(path.join(currentVendor, 'mjs/engine'), path.join(vendor, 'mjs/engine'));
        await symlink(path.join(currentVendor, 'js'), path.join(vendor, 'js'));
        process.env.HAKUNEKO_VENDOR = vendor;
        process.env.HAKUNEKO_CACHE = path.join(dir, 'cache');
        process.env.HAKUNEKO_FAVORITES_DIR = path.join(dir, 'favorites');
        for (const id of ['direct', 'cached', 'absent']) {
            await writeFile(path.join(connectors, id + '.mjs'), `
                export default class {
                    id = '${id}'; label = '${id}';
                    _getMangaList(done) { done(null, [{ id: 'manga', title: 'Sample Manga' }]); }
                    _getChapterList(item, done) { done(null, [{ id: '1', title: 'Chapter ' + item.id }]); }
                    ${id === 'direct' ? "async _searchPublicMangas() { return [{ id: 'manga', title: 'Sample Manga' }]; }" : ''}
                }
            `);
        }
        const { initialize, run, registerGlobalManga, searchGlobalSource } = await import('./engine.mjs');
        const entries = await initialize(async req => {
            const url = new URL(req.url);
            assert.equal(url.host, 'api.mangadex.org');
            assert.equal(url.searchParams.get('title'), 'One Piece');
            return Response.json({ result: 'ok', data: [{ id: 'manga', attributes: {
                title: { 'ja-ro': 'One Piece' }, altTitles: [{ ja: 'ワンピース' }],
            } }] });
        });
        const source = id => entries.find(entry => entry.id === id);
        const title = await searchGlobalSource(source('direct'), 'Sample Manga');
        assert.equal(title[0].id, 'manga');
        assert.equal(await searchGlobalSource(source('cached'), 'Sample Manga'), null);
        await run({ action: 'titles', id: 'cached', query: '', offset: 0 });
        const cached = await searchGlobalSource(source('cached'), 'Sample Manga');
        assert.equal(cached[0].title, 'Sample Manga');
        assert.equal(await searchGlobalSource(source('absent'), 'Sample Manga'), null);
        const dex = await searchGlobalSource({ id: 'mangadex' }, 'One Piece');
        assert.equal(dex[0].aliases[1], 'ワンピース');
        const row = registerGlobalManga(source('cached'), cached[0]);
        const actual = await run({ action: 'chapters', id: row.id, query: '', offset: 0 });
        assert.deepEqual(actual.rows.map(item => item.label), ['Chapter manga']);
        const newToken = registerGlobalManga(source('cached'), cached[0]);
        assert.notEqual(newToken.id, row.id);
        const reopened = await run({ action: 'chapters', id: newToken.id, query: '', offset: 0 });
        assert.match(actual.readingKey, /^[a-f0-9]{64}$/);
        assert.equal(reopened.readingKey, actual.readingKey);
    } finally { await rm(dir, { recursive: true, force: true }); }
});
