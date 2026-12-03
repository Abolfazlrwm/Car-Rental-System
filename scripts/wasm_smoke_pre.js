/* Node smoke test for the WebAssembly build (not shipped).
 *
 * Same keyboard bridge as docs-site/demo/pre.js, but the scripted
 * session is queued up front (lines complete immediately, so the
 * program never really waits) and stdout is captured for assertions.
 *
 * Two phases (v3.14.0), driven by CRS_PHASE:
 *   1 — fresh boot: seeded fleet, manager login, reports, PDF,
 *       *Save data to disk* (option 14), save & logout, exit. The
 *       file-backed localStorage shim then holds the session.
 *   2 — restore boot: the shim replays phase 1's storage, the
 *       program must bring the session back (no reseed) and accept
 *       the manager login again.
 *
 * The shim stands in for browser localStorage; keys under "crs.*"
 * are exactly what the program writes (see mainApp.cpp webStoreSync).
 */
var __crsInput = [];

var __fs = require('fs');
var __storePath = process.env.CRS_STORAGE || 'build/wasm_smoke_storage.json';
var __phase = process.env.CRS_PHASE || '1';

var __crsStore = {};
if (__phase === '2')
{
    try { __crsStore = JSON.parse(__fs.readFileSync(__storePath, 'utf8')); }
    catch (e) { console.log('FAIL phase-2 storage file missing'); process.exit(1); }
}
else
{
    try { __fs.unlinkSync(__storePath); } catch (e) { /* no stale file */ }
}

globalThis.localStorage = {
    getItem: function (k) {
        return Object.prototype.hasOwnProperty.call(__crsStore, k) ? __crsStore[k] : null;
    },
    setItem: function (k, v) {
        __crsStore[k] = String(v);
        __fs.writeFileSync(__storePath, JSON.stringify(__crsStore));
    },
    removeItem: function (k) {
        delete __crsStore[k];
        __fs.writeFileSync(__storePath, JSON.stringify(__crsStore));
    },
    key: function (i) {
        var ks = Object.keys(__crsStore);
        return i < ks.length ? ks[i] : null;
    },
    get length() { return Object.keys(__crsStore).length; }
};

Module['pushInput'] = function (text)
{
    var bytes = new TextEncoder().encode(text);
    for (var i = 0; i < bytes.length; i++)
        __crsInput.push(bytes[i]);
};

Module['inputPending'] = function () { return __crsInput.length; };

function __crsLineReady()
{
    return __crsInput.indexOf(10) !== -1;
}

function __crsTakeLine(buf, maxlen)
{
    var idx = __crsInput.indexOf(10);
    if (idx === -1)
        return 0;
    var n = Math.min(idx, maxlen);
    for (var i = 0; i < n; i++)
        Module.HEAPU8[buf + i] = __crsInput[i];
    __crsInput.splice(0, idx + 1);
    return n;
}

var __out = [];
Module['print'] = function (t) { __out.push(t); };

// (v3.10.0) Files the program hands over land here.
var __offers = [];
Module['crsFileOffered'] = function (name, bytes)
{
    __offers.push({ name: name, size: bytes.length, head: bytes.length ? bytes[0] : -1 });
};
Module['printErr'] = function (t) { __out.push('[err] ' + t); };

var __session, __checks;
if (__phase === '2')
{
    // login as the manager of the restored fleet, exit (16 saves again).
    __session = ['2', 'admin', 'manager123', '16'];
    __checks = function (text)
    {
        return [
            ['restored from storage',
             text.indexOf('Restored the previous session from browser storage') !== -1],
            ['no reseed', text.indexOf('First run: demo fleet') === -1],
            ['login', text.indexOf('Welcome, admin (Manager)!') !== -1],
            ['clean exit', text.indexOf('Goodbye!') !== -1],
            ['no stderr noise', !text.includes('[err]')],
        ];
    };
}
else
{
    // login as manager -> write all report files (option 10) -> PDF
    // (option 21, November 2026) -> Save data to disk (option 14) ->
    // save & logout (15) -> exit (3).
    __session = ['2', 'admin', 'manager123', '10', '21', '2026', '11', '14', '15', '3'];
    __checks = function (text)
    {
        var store = {};
        try { store = JSON.parse(__fs.readFileSync(__storePath, 'utf8')); } catch (e) {}
        return [
            ['banner', text.indexOf('Console edition') !== -1],
            ['seeded fleet', text.indexOf('First run: demo fleet') !== -1],
            ['login', text.indexOf('Welcome, admin (Manager)!') !== -1],
            ['pdf saved', text.indexOf('Saved to reports/all_reports_2026-11.pdf') !== -1],
            ['data saved', text.indexOf('Data saved to ./data') !== -1],
            ['five offers', __offers.length === 5],
            ['csv+json names',
             __offers.some(function (o) { return o.name === 'fleet_report.csv'; }) &&
                 __offers.some(function (o) { return o.name === 'bookings_report.csv'; }) &&
                 __offers.some(function (o) { return o.name === 'loyalty_report.csv'; }) &&
                 __offers.some(function (o) { return o.name === 'report.json'; })],
            ['json bytes',
             __offers.some(function (o) { return o.name === 'report.json' &&
                 o.head === 123 && o.size > 100; })],
            ['pdf bytes',
             __offers.some(function (o) { return o.name === 'all_reports_2026-11.pdf' &&
                 o.head === 37 && o.size > 800000; })],
            ['storage holds the fleet', typeof store['crs.users.csv'] === 'string' &&
                 store['crs.users.csv'].indexOf('username,salt,hash') === 0 &&
                 typeof store['crs.cars.csv'] === 'string' &&
                 typeof store['crs.reservations.csv'] === 'string'],
            ['clean exit', text.indexOf('Goodbye!') !== -1],
            ['no stderr noise', !text.includes('[err]')],
        ];
    };
}

__session.forEach(function (line) { Module['pushInput'](line + '\n'); });

Module['onRuntimeInitialized'] = function ()
{
    // The program polls for full lines and sleeps between polls
    // (emscripten_sleep unwinds callMain), so poll alongside it:
    // assert once the scripted session is consumed or a deadline
    // passes.
    Module.callMain([]);
    var deadline = Date.now() + 20000;
    var poll = setInterval(function ()
    {
        var pending = Module['inputPending']();
        if (pending !== 0 && Date.now() < deadline)
            return;
        clearInterval(poll);
        var text = __out.join('\n');
        var checks = __checks(text);
        var failed = 0;
        checks.forEach(function (c)
        {
            console.log((c[1] ? 'PASS ' : 'FAIL ') + c[0]);
            if (!c[1])
                failed++;
        });
        console.log('phase ' + __phase + ': ' + (checks.length - failed) + '/' + checks.length);
        console.log(failed === 0 ? 'WASM SMOKE TEST GREEN' : 'WASM SMOKE TEST RED');
        process.exit(failed === 0 ? 0 : 1);
    }, 100);
};
