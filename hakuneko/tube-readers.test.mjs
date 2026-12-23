import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('Tube readers use only public source-specific German manga and pages', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'tube-readers-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run } = await import('./engine.mjs');
    const { PNG } = await import('pngjs');
    const png = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 255) });
    const definitions = [
        { id: 'dragonballtube', label: 'DragonBall-Tube', file: 'DragonBallTube.mjs',
            origin: 'https://dragonball-tube.com', title: 'Dragon Ball Super', slug: 'dragonball-super' },
        { id: 'narutotube', label: 'Naruto-Tube', file: 'NarutoTube.mjs',
            origin: 'https://boruto.tube', title: 'Boruto', slug: 'boruto' },
    ];
    let imageCount = 0;
    await initialize(async req => {
        const url = new URL(req.url);
        const source = definitions.find(entry => entry.origin === url.origin);
        assert.ok(source, 'unexpected network origin ' + url.origin);
        const series = '/manga/' + source.slug;
        const chapter = series + '/5/1';
        const image = '/upload/manga/' + source.slug + '/page.png';
        const html = data => new Response('<html><body><script>window.__data = ' +
            JSON.stringify(data) + ';</script></body></html>', { headers: { 'content-type': 'text/html' } });
        const available = { is_available: true, lang: 'ger', number: 5, name: 'Beispiel', pages: 1, href: chapter };
        switch (url.pathname) {
        case '/':
            return new Response('<nav><a class="dropdown-item" href="' + series + '">' + source.title +
                '</a><a class="dropdown-item" href="/anime/boruto/folgen">Anime</a>' +
                '<a class="dropdown-item" href="/manga/light-novel">Light Novel</a>' +
                '<a class="dropdown-item" href="https://elsewhere.invalid/manga/demo">Anderer Host</a></nav>');
        case series:
            return html({ options: { isChapter: true }, category: { type: 'manga' }, entries: [
                available, { ...available, is_available: false, href: series + '/6/1' },
                { ...available, lang: 'eng', href: series + '/7/1' },
                { ...available, href: '/manga/fremd/8/1' },
                { ...available, href: 'https://elsewhere.invalid' + series + '/9/1' },
                { ...available, number: 10, href: series + '/10/1' },
            ] });
        case chapter: return html({ chapter: { pages: [{ url: image }] } });
        case series + '/10/1':
            return html({ chapter: { pages: [{ url: 'https://elsewhere.invalid/page.png' }] } });
        case image:
            imageCount++;
            return new Response(png, { headers: { 'content-type': 'image/png' } });
        default: throw new Error('Unexpected public path ' + url.pathname);
        }
    }, definitions);
    const action = (action, id) => run({ action, id, query: '', offset: 0 });
    for (const source of definitions) {
        const catalog = await action('titles', source.id);
        assert.deepEqual(catalog.rows.map(row => row.label), [source.title]);
        const chapters = await action('chapters', catalog.rows[0].id);
        assert.deepEqual(chapters.rows.map(row => row.label), ['5 - Beispiel [de]', '10 - Beispiel [de]']);
        await assert.rejects(action('read-open', chapters.rows[1].id), /unerwartete Bildadresse/);
        const page = await action('read-open', chapters.rows[0].id);
        assert.equal(page.total, 1);
        assert.equal(page.pixels.length, page.width * page.height);
    }
    assert.equal(imageCount, definitions.length);
});
