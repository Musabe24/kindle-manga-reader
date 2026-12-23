import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('German WEBTOON public catalogue and episode metadata in the current layout', async t => {
    const cache = await mkdtemp(path.join(tmpdir(), 'webtoon-catalog-'));
    t.after(() => rm(cache, { force: true, recursive: true }));
    process.env.HAKUNEKO_CACHE = cache;
    process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
    const { initialize, run } = await import('./engine.mjs');
    const title = '/de/fantasy/example/list?title_no=7';
    await initialize(async req => {
        const url = new URL(req.url);
        let html;
        if (url.pathname === '/de/genres') html = `<!DOCTYPE html><html><head><title>Test</title></head><body>
            <a class="_genre_title_a" href="${title}"><strong class="title">Beispiel</strong></a>
            <a class="_genre_title_a" href="${title}"><strong class="title">Beispiel</strong></a>
            <a class="_genre_title_a" href="https://invalid.example/de/fantasy/example/list?title_no=7"><strong class="title">Other</strong></a></body></html>`;
        else if (url.pathname === '/de/fantasy/example/list')
            html = url.searchParams.get('page') === '1' ? `
                <div class="detail_body"><a class="detail_list_link" href="/de/fantasy/example/ep01/viewer?title_no=7&amp;episode_no=1">
                <span class="subj"><span>Kapitel Eins</span></span><span class="tx">#1</span></a></div>` : '';
        else throw Error('Unexpected public metadata request: ' + url.pathname);
        const response = new Response(html, { headers: { 'content-type': 'text/html' } });
        Object.defineProperty(response, 'url', { value: url.href });
        return response;
    }, [{ id: 'linewebtoon-de', label: 'Line Webtoon (German)', file: 'LineWebtoonDE.mjs' }]);
    const options = { query: '', offset: 0 };
    const catalog = await run({ ...options, action: 'titles', id: 'linewebtoon-de' });
    assert.equal(catalog.total, 1);
    assert.equal(catalog.rows[0].label, 'Beispiel');
    const episodes = await run({ ...options, action: 'chapters', id: catalog.rows[0].id });
    assert.equal(episodes.total, 1);
    assert.equal(episodes.rows[0].label, '#1 - Kapitel Eins');
});
