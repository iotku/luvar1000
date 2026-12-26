// Runs before each script: what is easier to say in JavaScript than in C++. __host and __prototype are the player's.
(() => {
    'use strict';
    const host = __host, prototype = __prototype;
    const hidden = (object, name, value) => Object.defineProperty(object, name, { value, writable: true, configurable: true, enumerable: false });

    // What scripts make with "new", or ask "instanceof" for
    const type = (name, make) => {
        const T = function (...args) {
            if (!make) throw new TypeError(`${name} cannot be made with "new"`);
            return make(...args);
        };
        T.prototype = prototype(name);
        hidden(T.prototype, 'constructor', T);
        hidden(globalThis, name, T);
    };
    type('FbMetadbHandleList', host.handleList);
    type('GdiBitmap', host.copyBitmap);
    type('GdiFont', (...args) => gdi.Font(...args));
    type('FbTitleFormat', text => fb.TitleFormat(text));
    for (const name of ['FbMetadbHandle', 'FbFileInfo', 'FbTooltip', 'FbUiSelectionHolder', 'GdiGraphics', 'GdiRawBitmap', 'MenuObject', 'ContextMenuManager', 'MainMenuManager']) type(name);
    hidden(globalThis, 'ActiveXObject', function (name) { return host.activeX(name); });

    // list[3]: what is not found in the list itself or its prototype is asked for here
    const number = key => typeof key === 'string' && /^\d+$/.test(key);
    Object.setPrototypeOf(FbMetadbHandleList.prototype, new Proxy(Object.create(Object.prototype), {
        get: (target, key, list) => number(key) ? list.__at(Number(key)) : Reflect.get(target, key, list),
        set: (target, key, value, list) => number(key) ? (list.__set(Number(key), value), true) : Reflect.defineProperty(list, key, { value, writable: true, configurable: true, enumerable: true }),
        has: (target, key) => Reflect.has(target, key),
    }));
    hidden(FbMetadbHandleList.prototype, Symbol.iterator, function* () { for (let i = 0; i < this.Count; ++i) yield this.__at(i); });

    // Collections of Windows, which here are arrays
    hidden(globalThis, 'Enumerator', class Enumerator {
        constructor(all) { this.all = Array.from(all); this.i = 0; }
        atEnd() { return this.i >= this.all.length; }
        item() { return this.all[this.i]; }
        moveNext() { ++this.i; }
        moveFirst() { this.i = 0; }
    });

    fb.CreateHandleList = list => host.handleList(list);
    fb.CreateProfiler = (name = '') => {
        let from = Date.now();
        return {
            get Time() { return Date.now() - from; },
            Reset() { from = Date.now(); },
            Print(more = '') { console.log(`profiler (${name}): ${more} ${Date.now() - from} ms`); },
        };
    };

    // Answers that come later: through a callback, or as a promise
    const tell = (name, ...args) => { if (typeof globalThis[name] === 'function') globalThis[name](...args); };
    gdi.LoadImageAsync = (window, path) => {
        const id = host.loadImage(path, (image, path) => tell('on_load_image_done', id, image, path));
        return id;
    };
    gdi.LoadImageAsyncV2 = (window, path) => new Promise(done => host.loadImage(path, done));
    utils.GetAlbumArtAsync = (window, handle, kind = 0) => host.albumArt(handle, kind, image => tell('on_get_album_art_done', handle, kind, image, image ? handle.Path : ''));
    utils.GetAlbumArtAsyncV2 = (window, handle, kind = 0) => new Promise(done => host.albumArt(handle, kind, image => done({ image, path: image ? handle.Path : '' })));

    delete globalThis.__host;
    delete globalThis.__prototype;
})();
