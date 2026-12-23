import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdir, mkdtemp, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('title search uses a supported site search and preserves ranking outside initial browsing', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-title-search-'));
    const currentVendor = process.env.HAKUNEKO_VENDOR || path.resolve('build/dist/hakuneko-service/vendor');
    try {
        const vendor = path.join(dir, 'vendor');
        const connectorDir = path.join(vendor, 'mjs/connectors');
        await mkdir(connectorDir, { recursive: true });
        await symlink(path.join(currentVendor, 'mjs/engine'), path.join(vendor, 'mjs/engine'));
        await symlink(path.join(currentVendor, 'js'), path.join(vendor, 'js'));
        process.env.HAKUNEKO_VENDOR = vendor;
        process.env.HAKUNEKO_CACHE = path.join(dir, 'cache');
        process.env.HAKUNEKO_FAVORITES_DIR = path.join(dir, 'fav');
        await writeFile(path.join(connectorDir, 'SearchFixture.mjs'), `
            export default class {
                id = 'searchfixture'; label = 'Fixture';
                _getMangaList(done) { done(null, [{ id: 'browse', title: 'Recent title' }]); }
                async _searchPublicMangas(query) {
                    const response = await fetch('https://fixture.invalid/search?q=' + encodeURIComponent(query));
                    return response.json();
                }
            }
        `);
        const { initialize, run } = await import('./engine.mjs');
        const calls = [];
        await initialize(async request => {
            calls.push(new URL(request.url).searchParams.get('q'));
            return Response.json([{ id: 'z', title: 'Related alias' }, { id: 'a', title: 'Another result' },
                { id: 'z', title: 'Duplicate' }, { title: 'Missing ID' }]);
        }, [{ id: 'searchfixture', label: 'Fixture', file: 'SearchFixture.mjs' }]);
        const titles = async query => (await run({ action: 'titles', id: 'searchfixture', query, offset: 0 }))
            .rows.map(row => row.label);
        assert.deepEqual(await titles(''), ['Recent title']);
        assert.deepEqual(await titles(' manga x '), ['Related alias', 'Another result']);
        assert.deepEqual(await titles('manga x'), ['Related alias', 'Another result']);
        assert.deepEqual(calls, ['manga x']);
    } finally { await rm(dir, { recursive: true, force: true }); }
});
