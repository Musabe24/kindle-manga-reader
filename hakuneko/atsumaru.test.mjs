import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('Atsumaru: real search query, comic-only results, public chapters and ordered image URLs', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'atsumaru-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run } = await import('./engine.mjs');
    const { PNG } = await import('pngjs');
    const png = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 223) });
    const requestedImages = [];
    const queries = [];
    const comic = { id: 'm1', title: 'Visible Comic', poster: '/static/posters/m1.jpg',
        hidden: false, isAdult: false, medium: 'Comic', chapterCount: 2 };
    await initialize(async req => {
        const url = new URL(req.url);
        if (url.origin === 'https://cdn.atsu.moe') {
            requestedImages.push(url.pathname);
            return new Response(png, { headers: { 'content-type': 'image/png' } });
        }
        assert.equal(url.origin, 'https://atsu.moe');
        switch (url.pathname) {
        case '/collections/manga/documents/search':
            queries.push(url.searchParams.get('q'));
            assert.equal(url.searchParams.get('per_page'), '48');
            assert.equal(url.searchParams.get('filter_by'), 'medium:=Comic && hidden:=false && isAdult:=false');
            return Response.json({ found: 5, hits: [
                { document: comic }, { document: { ...comic, id: 'adult', isAdult: true } },
                { document: { ...comic, id: 'novel', medium: 'Novel' } },
                { document: { ...comic, id: 'hidden', hidden: true } },
                { document: { ...comic, id: 'empty', chapterCount: 0 } },
            ] });
        case '/api/manga/allChapters':
            assert.equal(url.searchParams.get('mangaId'), 'm1');
            return Response.json({ chapters: [
                { id: 'c1', title: 'First', number: 1, pageCount: 2 },
                { id: 'c2', title: 'Second', number: 2, pageCount: 2 },
                { id: 'c3', title: 'Empty', number: 3, pageCount: 0 },
            ] });
        case '/api/read/chapter':
            assert.equal(url.searchParams.get('mangaId'), 'm1');
            assert.equal(url.searchParams.get('chapterId'), 'c1');
            return Response.json({ readChapter: { id: 'c1', pages: [
                { number: 1, image: '/static/pages/s1/c1/b.png' },
                { number: 0, image: '/static/pages/s1/c1/a.png' },
            ] } });
        default: throw new Error('Unexpected public path ' + url.pathname);
        }
    }, [{ id: 'atsumaru', file: 'Atsumaru.mjs', label: 'Atsumaru' }]);
    const action = (action, id, offset = 0) => run({ action, id, query: '', offset });
    const catalog = await action('titles', 'atsumaru');
    assert.deepEqual(catalog.rows.map(row => row.label), ['Visible Comic']);
    const chapters = await action('chapters', catalog.rows[0].id);
    assert.deepEqual(chapters.rows.map(row => row.label), ['Second', 'First']);
    const page = await action('read-open', chapters.rows[1].id);
    assert.equal(page.total, 2);
    await action('read-page', page.token, 1);
    assert.deepEqual(requestedImages, ['/static/pages/s1/c1/a.png', '/static/pages/s1/c1/b.png']);
    // The main engine supplies _searchPublicMangas for nonempty queries;
    // also verify the connector's publicly queryable endpoint directly.
    const { default: Atsumaru } = await import('file://' + path.join(process.env.HAKUNEKO_VENDOR,
        'mjs/connectors/Atsumaru.mjs'));
    const matches = await new Atsumaru()._searchPublicMangas('alternate-name');
    assert.equal(matches[0].cover, 'https://cdn.atsu.moe/static/posters/m1.jpg');
    assert.deepEqual(queries, ['*', 'alternate-name']);
});
