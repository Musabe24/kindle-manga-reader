import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { decodeAvifImage, isAvif } from './avif.mjs';
import { pageBitmap } from './cover.mjs';

test('a standard AVIF page is rendered and malformed or oversized extents are rejected', async () => {
    const source = await readFile(new URL('fixtures/color-6x4.avif', import.meta.url));
    assert.equal(isAvif(source), true);
    const decoded = await decodeAvifImage(source);
    assert.deepEqual([decoded.width, decoded.height, decoded.data.length], [6, 4, 96]);
    assert.ok(decoded.data[0] < decoded.data[1] && decoded.data[1] < decoded.data[2]);
    const bitmap = await pageBitmap(source);
    assert.equal(bitmap.pixels.length, bitmap.width * bitmap.height);
    assert.ok(bitmap.pixels[0] > 80 && bitmap.pixels[0] < 150);
    const over = Buffer.from(source);
    over.writeUInt32BE(100_000, over.indexOf('ispe') + 8);
    await assert.rejects(decodeAvifImage(over), /zu gross/);
    await assert.rejects(decodeAvifImage(source.subarray(0, 60)), /ungueltig/);
});

test('AVIF pages can be exported as a PDF', async () => {
    const dir = await mkdtemp(path.join(tmpdir(), 'kindle-avif-'));
    try {
        process.env.HAKUNEKO_VENDOR ||= path.resolve('build/dist/hakuneko-service/vendor');
        const { makePDF } = await import('./engine.mjs');
        const data = await readFile(new URL('fixtures/color-6x4.avif', import.meta.url));
        const file = path.join(dir, 'page.pdf');
        assert.equal(await makePDF([new Blob([data])], file), 1);
        assert.equal((await readFile(file)).toString('ascii', 0, 4), '%PDF');
    } finally { await rm(dir, { recursive: true, force: true }); }
});
