import { DOMParser } from 'linkedom';

const roots = new WeakMap();
const fallback = new URL('https://hakuneko.invalid/');

function documentBase(element) {
    for (let node = element; node; node = node.parentNode) {
        const base = roots.get(node);
        if (base) return base;
    }
}

function attributeURL(element, attribute) {
    const value = element.getAttribute(attribute);
    if (value === null) return '';
    const base = documentBase(element);
    if (!base) return value;
    try { return new URL(value, base).href; } catch { return value; }
}

function accessor(prototype, field, get, set) {
    Object.defineProperty(prototype, field, { configurable: true, get, set });
}

export function installConnectorDOM(Connector, document) {
    const createDOM = Connector.prototype.createDOM;
    for (const [tag, attribute] of [
        ['a', 'href'], ['link', 'href'], ['img', 'src'], ['source', 'src'],
        ['script', 'src'], ['iframe', 'src'],
    ]) {
        const prototype = Object.getPrototypeOf(document.createElement(tag));
        accessor(prototype, attribute, function () { return attributeURL(this, attribute); },
            function (value) { this.setAttribute(attribute, value); });
    }
    const anchor = Object.getPrototypeOf(document.createElement('a'));
    accessor(anchor, 'text', function () { return this.textContent; },
        function (value) { this.textContent = value; });
    for (const key of ['origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']) {
        accessor(anchor, key, function () {
            try { return new URL(this.href)[key]; } catch { return key === 'origin' ? 'null' : ''; }
        }, key === 'origin' ? undefined : function (value) {
            try {
                const url = new URL(this.href);
                url[key] = value;
                this.href = url.href;
            } catch { /* Invalid links are unchanged, as in a browser. */ }
        });
    }
    const source = Object.getPrototypeOf(document.createElement('source'));
    accessor(source, 'srcset', function () { return this.getAttribute('srcset') || ''; },
        function (value) { this.setAttribute('srcset', value); });

    function parse(connector, content, replaceImages, clearIframes, responseURL) {
        let dom;
        if (/(?:<!doctype\s+html|<html[\s>])/i.test(content)) {
            // Complete pages must be parsed as documents. Assigning a complete
            // HTML document (including its doctype) to an HTML element can
            // produce a broken linkedom tree, even before selecting links.
            let html = content;
            if (replaceImages !== false) html = html.replace(/<img/g, '<source')
                .replace(/<\/img/g, '</source').replace(/<use/g, '<source').replace(/<\/use/g, '</source');
            if (clearIframes !== false) html = html.replace(/<iframe[^<]*?>/g, '<iframe>');
            dom = new DOMParser().parseFromString(html, 'text/html').documentElement;
            if (!dom) throw new Error('Die Quelle hat kein lesbares HTML-Dokument geliefert.');
        } else {
            dom = createDOM.call(connector, content, replaceImages, clearIframes);
        }
        const base = new URL(responseURL || connector.url || fallback.href);
        const href = dom.querySelector('base[href]')?.getAttribute('href');
        let resolved = base;
        if (href !== undefined) {
            try {
                const candidate = new URL(href, base);
                if (['https:', 'http:'].includes(candidate.protocol)) resolved = candidate;
            } catch { /* Keep the response URL if the HTML base is invalid. */ }
        }
        roots.set(dom, resolved);
        return dom;
    }
    Connector.prototype.createDOM = function (content, replaceImages, clearIframes) {
        return parse(this, content, replaceImages, clearIframes);
    };
    Connector.prototype.fetchDOM = async function (request, selector, retries = 0, encoding = 'utf8') {
        if (typeof request === 'string' || request instanceof URL)
            request = new Request(request, this.requestOptions);
        const response = await fetch(request.clone());
        if (response.status >= 500 && retries > 0) {
            await response.body?.cancel();
            await this.wait(2500);
            return this.fetchDOM(request, selector, retries - 1, encoding);
        }
        const content = response.headers.get('content-type') || '';
        // Some list endpoints return empty/HTML 404 to indicate the last page.
        // Never feed an HTTP error page to selectors as if it were the catalogue.
        if (response.status === 404 && selector && /text\/html/i.test(content)) return [];
        if (!response.ok)
            throw new Error('Quelle antwortet mit HTTP ' + response.status + ' (' + new URL(request.url).hostname + ').');
        const dom = parse(this, new TextDecoder(encoding).decode(await response.arrayBuffer()),
            undefined, undefined, response.url || request.url);
        return selector ? [...dom.querySelectorAll(selector)] : dom;
    };
    const getAbsolutePath = Connector.prototype.getAbsolutePath;
    Connector.prototype.getAbsolutePath = function (reference, base) {
        const responseBase = reference?.getAttribute && documentBase(reference);
        if (responseBase) {
            const value = reference.getAttribute('src') ?? reference.getAttribute('href');
            if (value !== null) return new URL(value, responseBase).href;
        }
        return getAbsolutePath.call(this, reference, base);
    };
    return fallback;
}
