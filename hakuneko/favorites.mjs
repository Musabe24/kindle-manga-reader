import { mkdir, readFile, rename, stat, unlink, writeFile } from 'node:fs/promises';
import { randomUUID } from 'node:crypto';
import path from 'node:path';

const maxFavorites = 2048;
const maxBytes = 8 * 1024 * 1024;
const state = process.env.HAKUNEKO_FAVORITES_DIR || '/mnt/us/kindlemanga';

export function seriesKey(source, id) { return JSON.stringify([source, id]); }

export function favorites(kind, directory = state) {
    const filename = path.join(directory, 'favorites-' + kind + '-v1.json');
    const valid = kind === 'sources' ?
        item => typeof item === 'string' && item.length > 0 && item.length <= 191 :
        item => item && typeof item.source === 'string' && item.source.length > 0 && item.source.length <= 191 &&
            (typeof item.id === 'string' && item.id.length > 0 && item.id.length <= 4096 ||
             Number.isSafeInteger(item.id)) &&
            typeof item.title === 'string' && item.title.length > 0 && item.title.length <= 512 &&
            (item.cover === undefined || typeof item.cover === 'string' && item.cover.length <= 4096);
    const key = kind === 'sources' ? item => item : item => seriesKey(item.source, item.id);
    let entries;
    let pending = Promise.resolve();
    async function read() {
        if (entries) return entries;
        try {
            if ((await stat(filename)).size > maxBytes) throw new Error('Datei ist zu gross.');
            const items = JSON.parse(await readFile(filename, 'utf8'));
            if (!Array.isArray(items) || items.length > maxFavorites || !items.every(valid))
                throw new Error('Ungueltige Favoriten-Datei.');
            return entries = new Map(items.map(item => [key(item), item]));
        } catch (error) {
            if (error.code === 'ENOENT') return entries = new Map();
            throw new Error('Favoriten konnten nicht gelesen werden; die Datei wurde nicht veraendert.', { cause: error });
        }
    }

    return {
        async list(strict = false) {
            try { return await read(); }
            catch (error) {
                if (strict) throw error;
                return new Map();
            }
        },
        toggle(item) {
            const work = pending.then(async () => {
                if (!valid(item)) throw new Error('Dieser Eintrag kann nicht gespeichert werden.');
                const updated = new Map(await read());
                const id = key(item);
                const starred = !updated.delete(id);
                if (starred) updated.set(id, item);
                const data = JSON.stringify([...updated.values()]);
                if (updated.size > maxFavorites || Buffer.byteLength(data) > maxBytes)
                    throw new Error('Favoritenliste ist voll.');
                const temp = filename + '.' + randomUUID() + '.tmp';
                try {
                    await mkdir(directory, { recursive: true });
                    await writeFile(temp, data, { flag: 'wx' });
                    await rename(temp, filename);
                } catch (error) {
                    throw new Error('Favorit konnte nicht gespeichert werden.', { cause: error });
                } finally {
                    await unlink(temp).catch(() => {});
                }
                entries = updated;
                return starred;
            });
            pending = work.catch(() => {});
            return work;
        },
    };
}
