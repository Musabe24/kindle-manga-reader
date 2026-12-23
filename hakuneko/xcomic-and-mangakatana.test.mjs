import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

test('XComic and MangaKatana use only literal public reader links and normal search', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'xcomic-and-katana-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    const vendor = process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    process.env.HAKUNEKO_FAVORITES_DIR = path.join(cache, 'favorites');
    const { initialize, run } = await import('./engine.mjs');
    const { PNG } = await import('pngjs');
    const png = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 255) });
    const responded = new Set();
    const katanaImage = 'https://i1.mangakatana.com/token/preissued%3Avalue/01.png';
    const xcomicImage = 'https://i03.img01.org/_f/ab/cd/image.png';
    const xcomicTitle = '<a href="/title/abc"><img src="/_f/cover.jpg" alt="Example XComic"></a>';
    const katanaTitle = '<div id="book_list"><div class="item"><h3 class="title"><a href="/manga/example.42">Example MangaKatana</a></h3></div></div>';
    const fixture = new Map([
        ['https://xcomic.me/search', xcomicTitle],
        ['https://xcomic.me/search?word=Example', xcomicTitle],
        ['https://xcomic.me/title/abc', '<a href="/source/edition">Edition</a>'],
        ['https://xcomic.me/source/edition', '<a href="/chapter/c2">Chapter 2</a><a href="/source/edition?page=2">2</a>'],
        ['https://xcomic.me/source/edition?page=2', '<a href="/chapter/c1">Chapter 1</a>'],
        ['https://xcomic.me/chapter/c2', '<script type="qwik/state">' +
            JSON.stringify([[0, 'imageUrls', 4, [0, xcomicImage]]]) + '</script>'],
        ['https://mangakatana.com/manga', katanaTitle],
        ['https://mangakatana.com/?search=Example&search_by=m_name', katanaTitle],
        ['https://mangakatana.com/manga/example.42', '<div id="ch_tab"><div class="chapter"><a href="/manga/example.42/c2">Chapter 2</a></div></div>'],
        ['https://mangakatana.com/manga/example.42/c2', "<script>var thzq=['" + katanaImage + "',];</script>"],
    ]);
    const entries = [
        { id: 'xcomic', label: 'XComic', file: 'XComic.mjs' },
        { id: 'mangakatana', label: 'MangaKatana', file: 'MangaKatana.mjs' },
    ];
    await initialize(async req => {
        responded.add(req.url);
        if ([katanaImage, xcomicImage].includes(req.url))
            return new Response(png, { headers: { 'content-type': 'image/png' } });
        assert.ok(fixture.has(req.url), 'Unexpected public URL: ' + req.url);
        return new Response('<html><body>' + fixture.get(req.url) + '</body></html>', {
            headers: { 'content-type': 'text/html' },
        });
    }, entries);
    const action = (action, id) => run({ action, id, query: '', offset: 0 });
    for (const entry of entries) {
        const { default: Adapter } = await import(pathToFileURL(path.join(vendor, 'mjs/connectors', entry.file)));
        const results = await new Adapter()._searchPublicMangas('Example');
        assert.ok(results.length, entry.id + ": " + Array.from(responded).join(", "));
        assert.equal(results[0].title, 'Example ' + entry.label);
        const titles = await action('titles', entry.id);
        const chapters = await action('chapters', titles.rows[0].id);
        assert.equal(chapters.total, entry.id === 'xcomic' ? 2 : 1);
        const frame = await action('read-open', chapters.rows[0].id);
        assert.equal(frame.pixels.length, frame.width * frame.height);
    }
    assert.ok(responded.has(xcomicImage));
    assert.ok(responded.has(katanaImage));
});
