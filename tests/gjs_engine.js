// The other end of tests/gjs_engine.h: runs scripts for it in gjs, one JSON message in each line.
const { GLib, Gio, GioUnix } = imports.gi;
const Unix = GioUnix ?? Gio;
const input = new Gio.DataInputStream({ base_stream: new Unix.InputStream({ fd: 0, close_fd: false }) });
const output = new Unix.OutputStream({ fd: 1, close_fd: false });
const encoder = new TextEncoder();
const JSONs = JSON.stringify, JSONp = JSON.parse;

const write = message => output.write_all(encoder.encode(JSONs(message) + '\n'), null);
const read = () => {
    const [line] = input.read_line_utf8(null);
    if (line === null) imports.system.exit(0);
    return JSONp(line);
};

const objects = new WeakMap(), prototypes = {}, functions = [], numbers = new Map();
const prototype = kind => prototypes[kind] ??= {};
const pack = (v, depth = 0) => {
    if (depth > 32) throw new Error('an object is nested too deeply, or contains itself');
    if (v === undefined) return { is: 'undefined' };
    if (v === null || typeof v === 'boolean' || typeof v === 'string') return { is: 'plain', v };
    if (typeof v === 'number') return { is: 'number', v: String(v) };
    if (typeof v === 'function') {
        if (!numbers.has(v)) { numbers.set(v, functions.length); functions.push(v); }
        return { is: 'function', v: numbers.get(v) };
    }
    if (typeof v !== 'object') return { is: 'plain', v: String(v) };
    if (objects.has(v)) return { is: 'object', v: objects.get(v) };
    if (Array.isArray(v)) return { is: 'list', v: v.map(i => pack(i, depth + 1)) };
    return { is: 'map', v: Object.entries(v).map(([k, i]) => [k, pack(i, depth + 1)]) };
};
const unpack = m => {
    switch (m.is) {
    case 'undefined': return undefined;
    case 'number': return Number(m.v);
    case 'function': return functions[m.v];
    case 'list': return m.v.map(unpack);
    case 'map': return Object.fromEntries(m.v.map(([k, v]) => [k, unpack(v)]));
    case 'object': {
        const o = Object.create(prototype(m.kind));
        objects.set(o, m.v);
        return o;
    }
    default: return m.v;
    }
};

// Runs what it is told until the answer to a question of ours is there
function serve(waiting) {
    for (;;) {
        const m = read();
        if (m.answer !== undefined) { if (waiting) return m; continue; }
        try {
            let out;
            if (m.define) define(m.define);
            else if (m.run !== undefined) out = (0, eval)(m.run.replace(/^'use strict';$/m, '').replace(/^(const|let) /gm, 'var ').replace(/^class (\w+)/gm, 'var $1 = class $1') + `\n//# sourceURL=${m.file}`); // all stays global, as in a real script
            else if (m.has) out = typeof globalThis[m.has] === 'function';
            else out = (m.call ? globalThis[m.call] : functions[m.function])(...m.args.map(unpack));
            while (GLib.MainContext.default().iteration(false)); // promises
            write({ done: pack(out) });
        } catch (e) {
            write({ failed: e instanceof Error || e?.stack ? `${e}\n${e.stack ?? ''}`.trim() : String(e) });
        }
    }
}
function ask(number, self, args) {
    write({ host: number, self: objects.get(self) ?? -1, args: args.map(a => pack(a)) });
    const m = serve(true);
    if (m.problem !== undefined) throw new Error(m.problem);
    return unpack(m.answer);
}
function define(members) {
    for (const [i, { type, owner, name }] of members.entries()) {
        let on = globalThis;
        if (/^[A-Z]/.test(owner)) on = prototype(owner);
        else if (owner && owner !== 'window') { // which gjs has already, and keeps: it is the global object
            if (!mine.has(owner) && Object.getOwnPropertyDescriptor(globalThis, owner)?.configurable !== false) Object.defineProperty(globalThis, owner, { value: {}, writable: true, configurable: true });
            mine.add(owner);
            on = globalThis[owner];
        }
        const f = function (...args) { return ask(i, this, args); };
        if (type === 0 && Object.getOwnPropertyDescriptor(on, name)?.configurable === false) on[name] = f; // its own timers
        else if (type === 0) Object.defineProperty(on, name, { value: f, writable: true, configurable: true, enumerable: true });
        else Object.defineProperty(on, name, { ...(Object.getOwnPropertyDescriptor(on, name) ?? {}), [type === 1 ? 'get' : 'set']: f, configurable: true, enumerable: true });
    }
    Object.defineProperty(globalThis, '__prototype', { value: prototype, configurable: true });
}
const mine = new Set();
serve(false);
