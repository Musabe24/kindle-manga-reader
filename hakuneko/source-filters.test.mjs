import test from 'node:test';
import assert from 'node:assert/strict';
import { matchSources, normalizeTags, sourceFilterOptions } from './source-filters.mjs';

const entries = [
    { id: 'mangadex', label: 'MangaDex', tags: ['multi-lingual', 'manga'] },
    { id: 'webtoon-de', label: 'Line Webtoon', tags: normalizeTags([' German ', 'Webtoons', 'GERMAN']) },
    { id: 'webtoon-en', label: 'Line Webtoon', tags: ['english', 'webtoon'] },
    { id: 'fixture', label: 'Öffentliche Testquelle', tags: ['german', 'manga'] },
    { id: 'old', label: 'Alter Index ohne Tags' },
];
const find = (query, language, media) => matchSources(entries, query, language, media,
    label => label.replace('Ö', 'Oe')).map(entry => entry.id);

test('Sprach- und Medienfilter werden mit der Namenssuche kombiniert', () => {
    assert.deepEqual(find('WEBTOON', 'german', 'webtoon'), ['webtoon-de']);
    assert.deepEqual(find('webtoon-en', '', 'webtoon'), ['webtoon-en']);
    assert.deepEqual(find('WEBTOON', 'german', 'manga'), []);
    assert.deepEqual(find('oeffentliche', 'german', ''), ['fixture']);
    assert.deepEqual(find('', '', ''), entries.map(entry => entry.id));
});
test('Filterliste enthält nur vorhandene Tags und die Option Alle', () => {
    assert.deepEqual(sourceFilterOptions(entries, 'language').map(row => row.id),
        ['all', 'german', 'english', 'multi-lingual']);
    assert.deepEqual(sourceFilterOptions(entries, 'media').map(row => row.id),
        ['all', 'manga', 'webtoon']);
    assert.deepEqual(normalizeTags(null), []);
    assert.throws(() => sourceFilterOptions(entries, '__proto__'), /Unbekannte Filtergruppe/);
    assert.throws(() => find('', '__proto__', 'manga'), /Unbekannter Quellenfilter/);
});
