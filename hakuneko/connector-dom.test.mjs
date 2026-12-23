import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('Kindle engine: catalog, chapters and image links with real Madara connector', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'hakuneko-test-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run, makePDF } = await import('./engine.mjs');
    const vendor = process.env.HAKUNEKO_VENDOR;
    const { default: Connector } = await import(path.join(vendor, 'mjs/engine/Connector.mjs'));
    const origin = 'https://www.astrallibrary.net';
    const { PNG } = await import('pngjs');
    const image = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 255) });
    let requests = 0;
    await initialize(async request => {
        const url = new URL(request.url);
        let body, status = 200, type = 'text/html';
        if (url.pathname === '/wp-admin/admin-ajax.php') {
            assert.equal(request.method, 'POST');
            requests++;
            body = requests === 1 ? '<div class="post-title"><h3><a href="/manga/test/">Test Comic</a></h3></div>' : '';
        } else if (url.pathname === '/manga/test/') {
            body = '<html><body><li class="wp-manga-chapter"><a href="chapter-1/">Test Comic Chapter 1</a></li></body></html>';
        } else if (url.pathname === '/manga/test/chapter-1/') {
            body = '<div class="page-break"><img src="pages/1.png"></div>';
        } else if (url.pathname === '/manga/test/chapter-1/pages/1.png') {
            assert.equal(request.headers.get('x-referer'), origin + '/manga/test/chapter-1/?style=list');
            body = image;
            type = 'image/png';
        } else if (url.pathname === '/redirected') {
            body = '<head><base href="../assets/"></head><a href="series?sort=1#c">Read <b>this</b></a><img src="//cdn.example/p.png">';
            const response = new Response(body, { headers: { 'content-type': type } });
            Object.defineProperty(response, 'url', { value: 'https://new.example/path/nested/index.html' });
            return response;
        } else if (url.pathname === '/not-found') {
            return new Response(null, { status: 404 });
        } else if (url.pathname === '/last-page') {
            body = '<html><a href="/wrong">404 page</a></html>';
            status = 404;
        } else {
            throw new Error('Unexpected request: ' + request.url);
        }
        return new Response(body, { status, headers: { 'content-type': type } });
    }, [{ id: 'astrallibrary', label: 'Astral Library', file: 'AstralLibrary.mjs' }]);
    const options = { query: '', offset: 0 };
    const catalog = await run({ ...options, action: 'titles', id: 'astrallibrary' });
    assert.equal(catalog.total, 1);
    assert.equal(catalog.rows[0].label, 'Test Comic');
    const chapters = await run({ ...options, action: 'chapters', id: catalog.rows[0].id });
    assert.equal(chapters.total, 1);
    assert.equal(chapters.rows[0].label, 'Chapter 1');
    const pdf = path.join(cache, 'chapter.pdf');
    const written = await run({ ...options, action: 'download', id: chapters.rows[0].id },
        async (_chapter, prepare) => {
            const { images, count, clear } = await prepare();
            assert.equal(count, 1);
            const written = await makePDF(images, pdf);
            await clear();
            return written;
        });
    assert.equal(written, 1);

    const legacy = new Connector();
    legacy.url = 'https://reader.example';
    const [anchor, source] = await legacy.fetchDOM(legacy.url + '/redirected', 'a, source');
    assert.equal(anchor.text, 'Read this');
    assert.equal(anchor.href, 'https://new.example/path/assets/series?sort=1#c');
    assert.equal(anchor.pathname, '/path/assets/series');
    assert.equal(anchor.search, '?sort=1');
    assert.equal(legacy.getRelativeLink(anchor), anchor.href);
    assert.equal(source.src, 'https://cdn.example/p.png');
    assert.equal(source.getAttribute('src'), '//cdn.example/p.png');
    assert.deepEqual(await legacy.fetchDOM(legacy.url + '/last-page', 'a'), []);
    await assert.rejects(legacy.fetchDOM(legacy.url + '/not-found', 'a'), /HTTP 404/);
});
