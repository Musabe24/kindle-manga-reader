import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('Weeb Central keeps its connector ID and reads the public Long Strip fragment', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'weebcentral-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run } = await import('./engine.mjs');
    const { PNG } = await import('pngjs');
    const png = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 223) });
    const requestedImages = [];
    const searchQueries = [];
    const s = '01J76XY7E827QQQT0ERKCGH4CD';
    const c = '01J8Z7WTD4218AGY0TGYYXZWZ2';
    const cdn = 'https://scans-hot.planeptune.us';
    const html = body => new Response(body, { headers: { 'content-type': 'text/html' } });
    await initialize(async req => {
        const url = new URL(req.url);
        if (url.origin === cdn) {
            requestedImages.push(url.pathname);
            return new Response(png, { headers: { 'content-type': 'image/png' } });
        }
        assert.equal(url.origin, 'https://weebcentral.com');
        switch (url.pathname) {
        case '/search/data':
            searchQueries.push(url.searchParams.get('text'));
            assert.equal(url.searchParams.get('limit'), '32');
            return html('<article><a class="link" href="/series/' + s + '/Example"><h2>Example</h2></a></article>');
        case '/series/' + s + '/full-chapter-list':
            return html('<a href="/chapters/' + c + '"><span class="grow"><span>Chapter 1</span></span></a>');
        case '/chapters/' + c + '/images':
            assert.equal(url.searchParams.get('reading_style'), 'long_strip');
            assert.equal(url.searchParams.get('current_page'), '1');
            return html('<section id="chapter-images"><img alt="Page 2" src="' + cdn + '/manga/series/b.png">' +
                '<img alt="Page 1" src="' + cdn + '/manga/series/a.png"><img alt="Logo" src="/logo.png"></section>');
        default: throw new Error('Unexpected public path ' + url.pathname);
        }
    }, [{ id: 'weebcentral', file: 'WeebCentral.mjs', label: 'Weeb Central' }]);
    const action = (action, id, offset = 0) => run({ action, id, query: '', offset });
    const catalog = await action('titles', 'weebcentral');
    assert.deepEqual(catalog.rows.map(row => row.label), ['Example']);
    const chapters = await action('chapters', catalog.rows[0].id);
    assert.deepEqual(chapters.rows.map(row => row.label), ['Chapter 1 [en]']);
    const page = await action('read-open', chapters.rows[0].id);
    assert.equal(page.total, 2);
    await action('read-page', page.token, 1);
    assert.deepEqual(requestedImages, ['/manga/series/a.png', '/manga/series/b.png']);
    const { default: WeebCentral } = await import('file://' + path.join(process.env.HAKUNEKO_VENDOR,
        'mjs/connectors/WeebCentral.mjs'));
    assert.equal((await new WeebCentral()._searchPublicMangas('example'))[0].title, 'Example');
    assert.deepEqual(searchQueries, [null, 'example']);
});
