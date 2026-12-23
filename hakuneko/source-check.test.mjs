import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { finishSourceRetries, retryAfterTime, scanSources, sourceChecks, sourceOutcome } from './source-check.mjs';

test('one hundred sources run concurrently and a free slot refills without waiting for a slow source', async () => {
    const ids = ['slow', 'bad', ...Array.from({ length: 123 }, (_, index) => String(index + 2))];
    const entries = ids.map(id => ({ id }));
    let active = 0, peak = 0, releaseSlow;
    const slowGate = new Promise(resolve => { releaseSlow = resolve; });
    const steps = [];
    const result = await scanSources(entries, async id => {
        peak = Math.max(peak, ++active);
        if (id === 'slow') await slowGate;
        else await new Promise(resolve => setImmediate(resolve));
        if (id === '100') releaseSlow();
        active--;
        return id !== 'bad';
    }, new AbortController().signal, (done, total, running) => steps.push([done, total, running]));
    assert.equal(peak, 100);
    assert.deepEqual([...result.keys()].sort(), ids.slice().sort());
    assert.equal(result.get('bad'), false);
    assert.equal(result.get('slow'), true);
    assert.deepEqual(steps.at(-1), [125, 125, 0]);
});

test('cancellation stops dispatching beyond the one hundred sources already in flight', async () => {
    const controller = new AbortController();
    const seen = [];
    const entries = Array.from({ length: 125 }, (_, id) => ({ id }));
    const scan = scanSources(entries, async id => {
        seen.push(id);
        await new Promise(resolve => setImmediate(resolve));
        controller.abort();
        return true;
    }, controller.signal, () => {});
    await assert.rejects(scan, { name: 'AbortError' });
    assert.deepEqual(seen, Array.from({ length: 100 }, (_, id) => id));
});

test('only positive fresh results survive reload; a rerun can revoke a previous result', async t => {
    const directory = await mkdtemp(path.join(tmpdir(), 'kindle-source-check-'));
    t.after(() => rm(directory, { recursive: true, force: true }));
    let now = 42_000;
    const file = path.join(directory, 'results.json');
    const original = sourceChecks(file, () => now);
    await original.save(new Map([['checked', 'catalog'], ['failed', 'unavailable'], ['keep', 'catalog'], ['site', 'reachable'], ['slow', 'temporary']]));
    const reopened = sourceChecks(file, () => now);
    await reopened.load();
    assert.equal(reopened.passed('checked'), true);
    assert.equal(reopened.passed('failed'), false);
    assert.equal(reopened.passed('untested'), false);
    assert.equal(reopened.status('failed'), 'unavailable');
    assert.equal(reopened.status('site'), 'reachable');
    assert.equal(reopened.status('slow'), 'temporary');
    assert.equal(reopened.status('untested'), undefined);
    await reopened.save(new Map([['checked', 'temporary']]));
    assert.equal(reopened.passed('checked'), false);
    assert.equal(reopened.passed('keep'), true);
    now += 86_400_000;
    assert.equal(reopened.passed('keep'), false);
});

test('a legacy result keeps confirmed catalogs but does not guess the reason for an old failure', async t => {
    const directory = await mkdtemp(path.join(tmpdir(), 'kindle-source-check-'));
    t.after(() => rm(directory, { recursive: true, force: true }));
    const file = path.join(directory, 'results.json');
    await writeFile(file, JSON.stringify({ version: 1, records: [
        ['confirmed', true, 1000], ['failed', false, 1000],
    ] }));
    const checks = sourceChecks(file, () => 2000);
    await checks.load();
    assert.equal(checks.status('confirmed'), 'catalog');
    assert.equal(checks.status('failed'), undefined);
    await checks.save(new Map([['failed', 'reachable']]));
    assert.equal(JSON.parse(await readFile(file, 'utf8')).version, 2);
});

test('probe outcomes distinguish actual titles from HTTP reachability and temporary errors', () => {
    assert.equal(sourceOutcome({ ok: true, reachable: true }).state, 'catalog');
    assert.equal(sourceOutcome({ reachable: true }).state, 'reachable');
    assert.equal(sourceOutcome({ reachable: true, temporary: true }).state, 'temporary');
    assert.equal(sourceOutcome({}).state, 'unavailable');
    assert.equal(sourceOutcome({ reachable: true, needsLarge: true }).retry, 'large');
    assert.equal(sourceOutcome({ ok: true, temporary: true }).retry, null);
});

test('retry waits respect numeric and date Retry-After, skip long cooldowns, and run sequentially once', async () => {
    let now = 1_767_225_600_000;
    const began = now;
    assert.equal(retryAfterTime('120', now), now + 120_000);
    assert.equal(retryAfterTime('Thu, 01 Jan 2026 00:00:04 GMT', now), now + 4000);
    assert.equal(retryAfterTime('unparseable', now), 0);
    const results = new Map([
        ['catalog', sourceOutcome({ ok: true })],
        ['reachable', sourceOutcome({ reachable: true })],
        ['unavailable', sourceOutcome({})],
        ['rate-limit', sourceOutcome({ temporary: true, retryAfter: now + 4000 })],
        ['long-limit', sourceOutcome({ temporary: true, retryAfter: now + 120_000 })],
        ['timeout', sourceOutcome({ temporary: true })],
        ['large', sourceOutcome({ reachable: true, needsLarge: true })],
    ]);
    const attempted = [];
    await finishSourceRetries(results, async id => {
        attempted.push([id, now - began]);
        return sourceOutcome({ ok: id !== 'timeout' });
    }, new AbortController().signal, () => {}, {
        now: () => now, wait: async delay => { now += delay; },
    });
    assert.deepEqual(attempted, [['large', 0], ['timeout', 2000], ['rate-limit', 4000]]);
    assert.equal(results.get('rate-limit').state, 'catalog');
    assert.equal(results.get('long-limit').state, 'temporary');
});

test('cancellation while waiting for a retry does not fetch again', async () => {
    const controller = new AbortController();
    const results = new Map([['timeout', sourceOutcome({ temporary: true })]]);
    await assert.rejects(finishSourceRetries(results, () => assert.fail('Unexpected retry'),
        controller.signal, () => {}, { wait: async () => controller.abort() }), { name: 'AbortError' });
});
