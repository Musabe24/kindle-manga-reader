import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { favorites, seriesKey } from './favorites.mjs';

test('local favorites persist, distinguish two sources, and serialize rapid changes', async () => {
    const directory = await mkdtemp(path.join(tmpdir(), 'kindle-favorites-'));
    try {
        const store = favorites('manga', directory);
        const first = { source: 'one', id: 32, title: 'Same title' };
        const second = { ...first, source: 'two' };
        const third = { ...first, id: '32' };
        assert.deepEqual(await Promise.all([store.toggle(first), store.toggle(second), store.toggle(third)]),
            [true, true, true]);
        const reopened = favorites('manga', directory);
        assert.deepEqual([...await reopened.list()], [
            [seriesKey('one', 32), first], [seriesKey('two', 32), second], [seriesKey('one', '32'), third],
        ]);
        assert.equal(await reopened.toggle(first), false);
        assert.deepEqual([...await favorites('manga', directory).list()].map(([, item]) => item), [second, third]);

        assert.equal(await favorites('sources', directory).toggle('one'), true);
        assert.deepEqual([...await favorites('sources', directory).list()].map(([id]) => id), ['one']);
        assert.deepEqual([...await favorites('manga', directory).list()].map(([, item]) => item), [second, third]);

        const file = path.join(directory, 'favorites-sources-v1.json');
        await writeFile(file, '{broken');
        const damaged = favorites('sources', directory);
        assert.equal((await damaged.list()).size, 0);
        await assert.rejects(damaged.toggle('two'), /nicht gelesen/);
        assert.equal(await readFile(file, 'utf8'), '{broken');
    } finally { await rm(directory, { recursive: true, force: true }); }
});
