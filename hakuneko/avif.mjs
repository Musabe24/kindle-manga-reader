import { readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import decode, { init } from '@jsquash/avif/decode.js';

const base = path.dirname(fileURLToPath(import.meta.url));
const fileLimit = 12 * 1024 * 1024;
const defaultPixels = 12_000_000;
let codec;

export function isAvif(bytes) {
    if (bytes.length < 20 || bytes.toString('ascii', 4, 8) !== 'ftyp') return false;
    const end = bytes.readUInt32BE(0);
    if (end < 16 || end > bytes.length || end > 256 || end % 4) return false;
    if (bytes.toString('ascii', 8, 12) === 'avif') return true;
    for (let i = 16; i < end; i += 4)
        if (bytes.toString('ascii', i, i + 4) === 'avif') return true;
    return false;
}

function checkSize(width, height, limit) {
    if (width < 1 || height < 1 || width > 8192 || height > 8192 || width * height > limit)
        throw new Error('Das AVIF-Bild ist zu gross.');
}

// Inspect image extent properties before invoking the decoder. Only walk the
// bounded metadata path, not arbitrary payloads, and require a still image.
function checkExtents(bytes, limit) {
    let count = 0;
    let boxes = 0;
    function inspect(start, stop, parent) {
        while (start < stop) {
            if (++boxes > 4096 || start + 8 > stop) throw new Error('AVIF-Metadaten ungueltig.');
            let size = bytes.readUInt32BE(start);
            const type = bytes.toString('ascii', start + 4, start + 8);
            let data = start + 8;
            if (size === 1) {
                if (start + 16 > stop || bytes.readUInt32BE(start + 8) !== 0)
                    throw new Error('AVIF-Metadaten ungueltig.');
                size = bytes.readUInt32BE(start + 12);
                data += 8;
            } else if (size === 0) size = stop - start;
            const end = start + size;
            if (end < data || end > stop) throw new Error('AVIF-Metadaten ungueltig.');
            if (parent === '' && type === 'moov') throw new Error('Animiertes AVIF wird nicht unterstuetzt.');
            if (parent === '' && type === 'meta') {
                if (data + 4 > end) throw new Error('AVIF-Metadaten ungueltig.');
                inspect(data + 4, end, 'meta');
            } else if ((parent === 'meta' && type === 'iprp') || (parent === 'iprp' && type === 'ipco')) {
                inspect(data, end, type);
            } else if (parent === 'ipco' && type === 'ispe') {
                if (data + 12 !== end) throw new Error('AVIF-Bildmasse ungueltig.');
                checkSize(bytes.readUInt32BE(data + 4), bytes.readUInt32BE(data + 8), limit);
                count++;
            }
            start = end;
        }
    }
    inspect(0, bytes.length, '');
    if (!count) throw new Error('AVIF-Bildmasse fehlen.');
}

export async function decodeAvifImage(bytes, limit = defaultPixels) {
    if (bytes.length > fileLimit || !isAvif(bytes)) throw new Error('AVIF-Datei ungueltig.');
    checkExtents(bytes, limit);
    codec ||= readFile(path.join(base, 'avif_dec.wasm'))
        .catch(error => {
            if (error.code !== 'ENOENT') throw error;
            return readFile(path.join(base, 'node_modules/@jsquash/avif/codec/dec/avif_dec.wasm'));
        }).then(data => init(new WebAssembly.Module(data)));
    await codec;
    let image;
    try { image = await decode(bytes); }
    catch (error) { throw new Error('AVIF-Bild konnte nicht gelesen werden.', { cause: error }); }
    checkSize(image.width, image.height, limit);
    return image;
}
