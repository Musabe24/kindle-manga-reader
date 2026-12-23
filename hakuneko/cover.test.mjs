import test from 'node:test';
import assert from 'node:assert/strict';
import { PNG } from 'pngjs';
import { pageBitmap } from './cover.mjs';

function image(width, height) {
    const png = new PNG({ width, height });
    png.data.fill(255);
    return PNG.sync.write(png);
}

test('online pages keep available detail without enlarging small sources', async () => {
    const small = await pageBitmap(image(30, 80));
    assert.deepEqual([small.width, small.height, small.pixels.length], [30, 80, 2400]);
    const regular = await pageBitmap(image(1400, 1800));
    assert.deepEqual([regular.width, regular.height], [1400, 1800]);
    const tall = await pageBitmap(image(1000, 5400));
    assert.deepEqual([tall.width, tall.height], [800, 4320]);
});
