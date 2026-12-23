import { readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import jpeg from 'jpeg-js';
import { PNG } from 'pngjs';
import { decodeAvifImage, isAvif } from './avif.mjs';
import decodeWebP, { init as initWebP } from '@jsquash/webp/decode.js';

const base = path.dirname(fileURLToPath(import.meta.url));
export const COVER_WIDTH = 480;
export const COVER_HEIGHT = 720;
const maxPixels = 12_000_000;
const maxCoverBytes = 6 * 1024 * 1024;
const pngSignature = Buffer.from('89504e470d0a1a0a', 'hex');

function checkDimensions(width, height, limit = maxPixels) {
    if (!width || !height || width * height > limit) throw new Error('Das Bild ist zu gross.');
}

let webp;
export async function decodeWebPImage(bytes, limit = maxPixels) {
    if (bytes.length < 30) throw new Error('WebP-Bild ist unvollstaendig.');
    const type = bytes.toString('ascii', 12, 16);
    if (type === 'VP8X') {
        checkDimensions(bytes.readUIntLE(24, 3) + 1, bytes.readUIntLE(27, 3) + 1, limit);
    } else if (type === 'VP8L' && bytes[20] === 0x2f) {
        const bits = bytes.readUInt32LE(21);
        checkDimensions((bits & 0x3fff) + 1, ((bits >>> 14) & 0x3fff) + 1, limit);
    } else if (type === 'VP8 ' && bytes[23] === 0x9d && bytes[24] === 1 && bytes[25] === 0x2a) {
        checkDimensions(bytes.readUInt16LE(26) & 0x3fff, bytes.readUInt16LE(28) & 0x3fff, limit);
    } else {
        throw new Error('WebP-Format wird nicht unterstuetzt.');
    }
    webp ||= readFile(path.join(base, 'webp_dec.wasm')).then(data => initWebP(new WebAssembly.Module(data)));
    await webp;
    const image = await decodeWebP(bytes);
    checkDimensions(image.width, image.height, limit);
    return image;
}

export async function coverBitmap(bytes) {
    return grayBitmap(bytes, COVER_WIDTH, COVER_HEIGHT, maxCoverBytes, 'Titelbild');
}

export async function pageBitmap(bytes) {
    return grayBitmap(bytes, 1600, 4320, 12 * 1024 * 1024, 'Seitenbild', false);
}

async function grayBitmap(bytes, maxWidth, maxHeight, maxBytes, label, upscale = true) {
    if (bytes.length < 24 || bytes.length > maxBytes) throw new Error(label + '-Datei ungueltig oder zu gross.');
    let image;
    if (bytes.subarray(0, 8).equals(pngSignature)) {
        checkDimensions(bytes.readUInt32BE(16), bytes.readUInt32BE(20));
        image = PNG.sync.read(bytes);
    } else if (bytes[0] === 0xff && bytes[1] === 0xd8) {
        image = jpeg.decode(bytes, { maxResolutionInMP: maxPixels / 1e6, maxMemoryUsageInMB: 64 });
    } else if (bytes.toString('ascii', 0, 4) === 'RIFF' && bytes.toString('ascii', 8, 12) === 'WEBP') {
        image = await decodeWebPImage(bytes);
    } else if (isAvif(bytes)) {
        image = await decodeAvifImage(bytes);
    } else {
        throw new Error(label + '-Format wird nicht unterstuetzt.');
    }
    const scale = Math.min(maxWidth / image.width, maxHeight / image.height, upscale ? Infinity : 1);
    const width = Math.max(1, Math.round(image.width * scale));
    const height = Math.max(1, Math.round(image.height * scale));
    const pixels = Buffer.allocUnsafeSlow(width * height);
    for (let y = 0; y < height; y++) {
        const inputY = Math.min(image.height - 1, Math.floor((y + 0.5) * image.height / height));
        for (let x = 0; x < width; x++) {
            const inputX = Math.min(image.width - 1, Math.floor((x + 0.5) * image.width / width));
            const offset = (inputY * image.width + inputX) * 4;
            const gray = (77 * image.data[offset] + 150 * image.data[offset + 1] + 29 * image.data[offset + 2]) / 256;
            const opacity = image.data[offset + 3] / 255;
            pixels[y * width + x] = Math.round(gray * opacity + 255 * (1 - opacity));
        }
    }
    return { width, height, pixels };
}

function publicURL(value, base) {
    if (typeof value !== 'string' || !value.trim()) return null;
    try {
        const url = new URL(value, base);
        return ['http:', 'https:'].includes(url.protocol) && !url.username && !url.password ? url : null;
    } catch { return null; }
}

function titleMatches(title, siteTitle) {
    const normalize = value => String(value || '').normalize('NFKC').toLowerCase()
        .replace(/[^\p{L}\p{N}]+/gu, '');
    const expected = normalize(title);
    const actual = normalize(siteTitle);
    return expected.length >= 3 && actual.includes(expected);
}

export async function loadCover(series) {
    const signal = AbortSignal.timeout(6500);
    const baseURL = series.connector.url;
    let imageURL = publicURL(series.cover, baseURL);
    let referer = baseURL;

    if (!imageURL && series.connector.id === 'mangadex' &&
        /^[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}$/i.test(series.id)) {
        const metadata = new URL('/manga/' + series.id, 'https://api.mangadex.org');
        metadata.searchParams.append('includes[]', 'cover_art');
        const response = await fetch(metadata, { signal });
        if (!response.ok) throw new Error('MangaDex-Titelbilddaten nicht erreichbar.');
        const { data } = await response.json();
        const file = data?.relationships?.find(item => item.type === 'cover_art')?.attributes?.fileName;
        if (typeof file === 'string' && /^[a-f0-9-]+\.(?:png|jpe?g|webp)$/i.test(file)) {
            imageURL = new URL('/covers/' + series.id + '/' + file + '.512.jpg', 'https://uploads.mangadex.org');
            referer = 'https://mangadex.org/';
        }
    }

    if (!imageURL && typeof series.id === 'string' && /^(?:\/[^/]|https?:\/\/)/.test(series.id)) {
        const detail = publicURL(series.id, baseURL);
        const source = publicURL(baseURL);
        if (!detail || !source || detail.origin !== source.origin) return null;
        const response = await fetch(detail, { signal });
        if (!response.ok) return null;
        const dom = new DOMParser().parseFromString(await response.text(), 'text/html');
        const cover = dom.querySelector('.summary_image img, .postbody .thumb img, .bigcontent .thumb img');
        const title = dom.querySelector('meta[property="og:title"]')?.getAttribute('content');
        const social = titleMatches(series.title, title) ?
            dom.querySelector('meta[property="og:image"], meta[name="twitter:image"]')?.getAttribute('content') : null;
        imageURL = publicURL(cover?.getAttribute('data-src') || cover?.getAttribute('data-lazy-src') ||
            cover?.getAttribute('src') || social, response.url || detail.href);
        referer = detail.href;
    }

    if (!imageURL || /(?:^|\/)(?:logo|placeholder|default-cover|favicon)(?:[-_.\/]|$)/i.test(imageURL.pathname))
        return null;
    const headers = { accept: 'image/jpeg,image/png,image/webp,image/*;q=0.8' };
    if (referer) headers.referer = referer;
    const response = await fetch(imageURL, { signal, headers });
    if (!response.ok) return null;
    return coverBitmap(Buffer.from(await response.arrayBuffer()));
}
