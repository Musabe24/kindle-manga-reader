import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('One Piece Tube: public chapter metadata, page requests and PDF', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'one-piece-tube-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run, makePDF, probeCatalog } = await import('./engine.mjs');
    const { PNG } = await import('pngjs');
    const image = PNG.sync.write({ width: 3, height: 4, data: Buffer.alloc(48, 255) });
    let visited = 0;
    let offline = false;
    await initialize(async req => {
        visited++;
        if (offline) throw Object.assign(new Error('DNS unavailable'), { code: 'ENOTFOUND' });
        const url = new URL(req.url);
        assert.equal(url.origin, 'https://onepiece.tube');
        let data;
        switch (url.pathname) {
        case '/manga/kapitel-mangaliste':
            data = { entries: [
                { is_available: true, lang: 'ger', href: '/manga/kapitel/7/1', number: 7, name: 'Beispiel' },
                { is_available: false, lang: 'ger', href: '/manga/kapitel/1/1' },
                { is_available: true, lang: 'ger', href: 'https://fixture.invalid/manga/kapitel/8/1' },
            ] };
            break;
        case '/manga/kapitel/7/1':
            data = { chapter: { pages: [{ url: '/images/7/1.png' }] } };
            break;
        case '/images/7/1.png':
            return new Response(image, { headers: { 'content-type': 'image/png' } });
        default:
            throw new Error('Unexpected public URL');
        }
        const html = '<!doctype html><html><body><script>window.__data = ' +
            JSON.stringify(data) + ';</script></body></html>';
        return new Response(html, { headers: { 'content-type': 'text/html' } });
    }, [{ id: 'onepiecetube', label: 'One Piece Tube', file: 'OnePieceTube.mjs' }]);
    const opts = { query: '', offset: 0 };
    const catalog = await run({ ...opts, action: 'titles', id: 'onepiecetube' });
    const chapters = await run({ ...opts, action: 'chapters', id: catalog.rows[0].id });
    assert.equal(chapters.total, 1);
    assert.equal(chapters.rows[0].label, '7 - Beispiel [de]');
    const pages = await run({ ...opts, action: 'download', id: chapters.rows[0].id },
        async (_chapter, prepare) => {
            const { images, clear } = await prepare();
            const pages = await makePDF(images, path.join(cache, 'test.pdf'));
            await clear();
            return pages;
        });
    assert.equal(pages, 1);
    const previous = visited;
    assert.equal(await probeCatalog('onepiecetube', () => visited > previous), true,
        'static list requires a network-backed chapter catalogue');
    offline = true;
    await assert.rejects(probeCatalog('onepiecetube', () => false), /DNS unavailable/,
        'an already cached catalogue may not mask a DNS failure');
});
