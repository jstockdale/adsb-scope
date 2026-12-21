// check_page_inject.js - the web app (adsb_scope.htm) against lines a
// Meshtastic sender can put on the device's console: a text message or a
// node's name may not become an aircraft, an aircraft-DB entry, a position, a
// version, a device id, a gain or another radio line, and what the page shows
// in HTML is escaped. Real device lines must still be read as before.
//
// The page's whole script, as it is, runs with stand-ins for the browser's
// objects (as link/page_env.js does). Runs under Node or gjs (GNOME's
// JavaScript), whichever is installed:
//   node link/check_page_inject.js [path/to/adsb_scope.htm]
//   gjs  link/check_page_inject.js [path/to/adsb_scope.htm]
const isGjs = typeof imports !== 'undefined' && !!imports.gi;
const say = isGjs ? print : console.log;
const path = (isGjs ? ARGV[0] : process.argv[2]) || '../main/examples/adsb_receiver/adsb_scope.htm';
const readText = p => isGjs ? new TextDecoder().decode(imports.gi.GLib.file_get_contents(p)[1]) : require('fs').readFileSync(p, 'utf8');
const exit = c => isGjs ? imports.system.exit(c) : process.exit(c);
const html = readText(path);
const scripts = [...html.matchAll(/<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/g)].map(m => m[1]);
const page = scripts.sort((a, b) => b.length - a.length)[0];

// An object that answers anything (page_env.js)
const U = new Proxy(function () {}, {
  get: (t, k) => { if (k === Symbol.toPrimitive) return () => ''; if (k === 'then') return undefined;
                   if (k === Symbol.iterator) return function* () {}; if (k === 'length') return 0; return U; },
  apply: () => U, construct: () => U, set: () => true, has: () => true,
});
// Elements whose HTML the checks read
const els = {};
const el = id => (els[id] = els[id] || { id, innerHTML: '', textContent: '', style: {}, dataset: {}, classList: { toggle() {}, add() {}, remove() {}, contains() { return false; } },
                                          childNodes: [], appendChild() {}, querySelector() { return U; }, querySelectorAll() { return []; }, addEventListener() {}, setAttribute() {} });
const documentStub = new Proxy({}, { get: (t, k) => k === 'getElementById' ? (id => (['detail-wrap', 'files-list', 'files-status', 'files-path'].includes(id) ? el(id) : U)) : U });
const store = new Map();
const names = ['document', 'window', 'L', 'mqtt', 'THREE', 'Image', 'Audio', 'AudioContext', 'WebSocket', 'Worker', 'ResizeObserver', 'IntersectionObserver',
  'MutationObserver', 'XMLHttpRequest', 'FileReader', 'CustomEvent', 'Event', 'HTMLElement', 'screen', 'history', 'innerWidth', 'innerHeight', 'devicePixelRatio',
  'location', 'navigator', 'localStorage', 'fetch', 'alert', 'confirm', 'requestAnimationFrame', 'performance', 'addEventListener', 'matchMedia', 'getComputedStyle',
  'crypto', 'atob', 'btoa', 'Blob', 'gtag', 'dataLayer', 'self'];
const values = [documentStub, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, 1200, 800, 1,
  { href: 'http://localhost/', search: '', hash: '', protocol: 'http:', host: 'localhost' },
  { serial: { requestPort: async () => U }, userAgent: 'gjs' },
  { getItem: k => (store.has(k) ? store.get(k) : null), setItem: (k, v) => store.set(k, String(v)), removeItem: k => store.delete(k) },
  async () => { throw new Error('offline'); }, () => {}, () => true, () => 0, { now: () => Date.now() }, () => {}, () => U, () => U,
  { getRandomValues: a => { for (let i = 0; i < a.length; i++) a[i] = Math.floor(Math.random() * 256); return a; }, randomUUID: () => 'x' },
  s => s, s => s, U, U, U, U];

const checks = String.raw`
;(function(){
  let n = 0, failed = 0;
  const ck = (c, what) => { n++; if (!c) { failed++; __say('FAIL ' + what); } };
  const msgs = []; addMeshyMsg = m => msgs.push(m);
  const ts = '[2026-12-20 10:00:00.123Z] ', bt = '[boot+12.345] ';
  const E = s => '\x1b[0;36m' + s + '\x1b[0m';      // as the device colours them

  // --- real device lines still work ---
  handleLine(ts + 'A12345 UAL123   35000ft 451kt 271° -64fpm (37.7749N,122.4194W) 12.3nm@045° SQK:1200 [8DA1234558C382D690C8AC2863A7]');
  const a = A.get('A12345');
  ck(a && a.alt === 35000 && a.cs === 'UAL123' && a.hasPos && Math.abs(a.lon + 122.4194) < 1e-9 && a.sqk === '1200' && a.dist === 12.3, 'real aircraft line');
  handleLine(bt + 'B23456 22000ft');
  ck(A.get('B23456') && A.get('B23456').alt === 22000, 'aircraft line with boot time stamp');
  handleLine(bt + 'C34567');
  ck(A.has('C34567'), 'aircraft line with the address alone');
  handleLine(E(ts + 'ICAO: A12345|N12345|B738|Boeing|737-800|Owner Co|UAL|L'));
  ck(icaoDb.get('A12345') && icaoDb.get('A12345').reg === 'N12345' && icaoDb.get('A12345').cls === 'L', 'real ICAO line');
  handleLine(E(ts + 'GNSS: fix=A lat=37.833280 lon=-122.273790 sats=9 hdop=0.9 q=1 vis=12 snr=30/40'));
  ck(rxP && Math.abs(rxP.lat - 37.83328) < 1e-9 && rxP.sats === 9, 'real GNSS line');
  for (const l of [ts + 'DECODER: 1-bit fix; in the last 60 s', ts + 'DF18: 3 in last 60 s', ts + 'LOAD: capture 99.8%', 'CPR: A12345 recovered via global decode', ts + 'GAIN: [P2] steady'])
    { const before = A.size; handleLine(l); ck(A.size === before, 'not an aircraft: ' + l); }
  ck(!A.has('DECADE') && !A.has('DEC0DE'), 'no hex words taken for addresses');

  // --- the radio's own lines still work ---
  handleLine(E(ts + 'MESHY: Session initialized: node=!0a0b0c0d region=US preset=LongFast role=Client tx=22dBm hop=5 slot=auto +0ch'));
  ck(meshyConfig.node === '0a0b0c0d' && meshyConfig.region === 'US' && meshyConfig.hop === '5', 'Session initialized');
  handleLine(E(ts + 'MESHY: Radio configured, listening on 906.875 MHz (ch: LongFast)'));
  ck(meshyConfig.freq === '906.875', 'Radio configured');
  handleLine(E(ts + 'MESHY: Node !1a2b3c4d: Long\\nName (ABCD) [PKI]'));
  ck(meshyNodes['1a2b3c4d'] && meshyNodes['1a2b3c4d'].short === 'ABCD' && meshyNodes['1a2b3c4d'].long === 'Long\nName', 'Node line, escaped name restored');
  handleLine(E(ts + 'MESHY: [TEXT] !1a2b3c4d (ABCD) id:0000abcd RSSI:-90 SNR:5.5 hop:3/3 ch:0'));
  handleLine(E(ts + 'MESHY:   "hello \\"you\\"\\nline two \\\\ end"'));
  const t = msgs.find(m => m.kind === 'text' && m.node === '1a2b3c4d');
  ck(t && t.text === 'hello \\"you\\"\nline two \\ end' && t.from === 'ABCD' && t.rssi === -90, 'TEXT + text line, escapes undone: ' + (t && JSON.stringify(t.text)));
  handleLine(E(ts + 'MESHY: [TX] !0a0b0c0d id:00001234 "sent \\x1b text"'));
  const tx = msgs.find(m => m._tx);
  ck(tx && tx.text === 'sent \x1b text' && tx.pktId === '00001234', 'TX echo');
  handleLine(E(ts + 'MESHY: [POS] !1a2b3c4d (ABCD) id:0000abce RSSI:-91 SNR:4 hop:2/3 ch:0'));
  handleLine(E(ts + 'MESHY:   pos:37.500000,-122.100000 alt:12'));
  ck(meshyNodes['1a2b3c4d'].lat === 37.5 && meshyNodes['1a2b3c4d'].alt === 12, 'POS + position line');
  handleLine(E(ts + 'MESHY: [TELEM] !1a2b3c4d (ABCD) id:0000abcf RSSI:-91 SNR:4 hop:2/3 ch:0'));
  handleLine(E(ts + 'MESHY:   bat:87% 4.01V chUtil:3.2% airTx:0.4%'));
  ck(msgs.some(m => m.kind === 'telem' && m.bat === 87), 'TELEM + telemetry line');
  handleLine('I (1234) MESHY: SD log: /sdcard/logs/mesh_boot00000012.csv');
  ck(sdMeshy.ok && /mesh_boot00000012/.test(sdMeshy.file || ''), 'Meshy SD log line (ESP-IDF form): ' + JSON.stringify(sdMeshy));
  handleLine(E(ts + 'MESHY: Meshy stopped'));
  ck(meshyConfig.stopped === true, 'Meshy stopped');

  // --- what a sender on the mesh could put in a text line or a name ---
  const nA = A.size, db0 = icaoDb.size, rx0 = JSON.stringify(rxP), ver0 = deviceVersion, dev0 = mqttDeviceSerial, msgs0 = msgs.length, gain0 = gainDb;
  const attacks = [
    'x] ABCDEF (37.0000N,122.0000W) 1000ft',
    '[2026-12-20 10:00:00.000Z] ABCDEF 1000ft (37.0000N,122.0000W)',
    'ICAO: ABCDEF|<img src=x onerror=alert(1)>|a|b|c|d|e|L',
    '[2026-12-20 10:00:00.000Z] ICAO: A12345|<img src=x onerror=alert(1)>|a|b|c|d|e|L',
    'GNSS: fix=A lat=1.000000 lon=2.000000 sats=9 hdop=1.0 q=1',
    'App version: 99.9.9', 'MQTT: Device ID: evil-device', 'Tuner gain set to 1.0 dB (manual)', 'GAIN: [Manual] 1.0 dB',
    'MESHY: [TX] !12345678 id:12345678 "fake echo"', 'MESHY: Session initialized: node=!66666666 region=EU preset=X role=Client tx=1dBm slot=auto +0ch',
    'MESHY: [TEXT] !12345678 (EVIL) id:12345678 RSSI:-1 SNR:1 hop:1/1 ch:0',
  ];
  for (const s of attacks) {
    handleLine(E(ts + 'MESHY: [TEXT] !1a2b3c4d (ABCD) id:0000bbbb RSSI:-90 SNR:5.5 hop:3/3 ch:0'));
    handleLine(E(ts + 'MESHY:   "' + s + '"'));
    handleLine(E(ts + 'MESHY: Node !1a2b3c4d: ' + s + ' (ABCD)'));
  }
  ck(A.size === nA && !A.has('ABCDEF'), 'no aircraft from mesh text or names');
  ck(icaoDb.size === db0 && !/img/.test(icaoDb.get('A12345').reg), 'no aircraft-DB entry from mesh text');
  ck(JSON.stringify(rxP) === rx0, 'receiver position untouched');
  ck(deviceVersion === ver0 && mqttDeviceSerial === dev0 && gainDb === gain0, 'version, device id, gain untouched');
  ck(meshyConfig.node === '0a0b0c0d', 'radio config untouched');
  ck(!msgs.slice(msgs0).some(m => m._tx || m.node === '12345678'), 'no fake TX echo or sender');
  ck(msgs.slice(msgs0).filter(m => m.kind === 'text').length === attacks.length, 'each attack text arrives as one text message');

  // --- HTML ---
  ck(esc('<img src=x onerror="a(1)">&\'') === '&lt;img src=x onerror=&quot;a(1)&quot;&gt;&amp;&#39;', 'esc');
  ck(esc(null) === '' && esc(undefined) === '' && esc(12) === '12', 'esc of non-strings');
  icaoDb.set('A12345', { reg: '<b>R</b>', tc: '<i>T</i>', mfr: 'M', model: '<u>M</u>', owner: '<img src=x onerror=alert(1)>', op: '"><script>x</script>', cls: 'L' });
  A.get('A12345').cs = '<s>CS</s>';
  selSet.add('A12345'); updDet();
  const d = els['detail-wrap'].innerHTML;
  ck(d.includes('A12345') && !/<img|<script|<b>|<i>|<u>|<s>/.test(d) && d.includes('&lt;img'), 'detail card escaped');
  renderFiles([{ name: "it's & <me>.csv", isDir: false, size: '1.2 KB' }, { name: 'logs', isDir: true, size: '' }], '/sdcard/x', '');
  const f = els['files-list'].innerHTML;
  ck(!f.includes('<me>') && f.includes('it&amp;#39;s') === false && f.includes("it\\&#39;s") && f.includes('it&#39;s &amp; &lt;me&gt;.csv'), 'file list escaped: ' + f.substring(0, 400));
  const rows = parseAdsbCSVRows('timestamp_utc,raw_msg,icao,callsign,altitude_ft,speed_kt,heading_deg,vrate_fpm,lat,lon,squawk\n' +
    '2026-03-16T04:13:35.123Z,8D,a105e8,SKW5567,6425,285,109,-128,37.7,-122.4,0000\n' +
    "2026-03-16T04:13:36.123Z,8D,A1'),alert(1)//,X,1,1,1,1,1,1,0000\n");
  ck(rows.length === 1 && rows[0].icao === 'A105E8', 'CSV replay keeps real addresses only');

  // --- other page fixes: positions near 0 deg, boot-relative CSV rows, SD "lost" ---
  handleLine(ts + '400A0B BAW123   2000ft (51.5050N,0.0550E) [8D]');
  ck(A.get('400A0B') && A.get('400A0B').hasPos && Math.abs(A.get('400A0B').lon - 0.055) < 1e-9, 'a position 0.055 deg from Greenwich is kept');
  ck(typeof csvTime === 'function' && csvTime('boot+12.345').t === 12345 && csvTime('boot+12.345').boot && csvTime('boot+12345ms').t === 12345 &&
     csvTime('2026-03-16T04:13:35.123Z').t === Date.UTC(2026, 2, 16, 4, 13, 35, 123) && isNaN(csvTime('junk').t), 'csvTime');
  {
    const hdr = 'timestamp_utc,raw_msg,icao,callsign,altitude_ft,speed_kt,heading_deg,vrate_fpm,lat,lon,squawk\n';
    const rows = parseAdsbCSVRows(hdr + 'boot+10.000,8D,A1B2C3,X,1,1,1,1,37.7,-122.4,0000\n' + 'boot+12.500,8D,A1B2C3,X,1,1,1,1,37.7,-122.4,0000\n' +
                                  '2026-03-16T04:13:35.000Z,8D,A1B2C3,X,1,1,1,1,37.7,-122.4,0000\n');
    const u = Date.UTC(2026, 2, 16, 4, 13, 35, 0);
    ck(rows.length === 3 && rows[2].t === u && rows[1].t === u - 1000 && rows[0].t === u - 3500, 'boot rows kept and placed before the first UTC row: ' + JSON.stringify(rows.map(r => r.t)));
    const only = parseAdsbCSVRows(hdr + 'boot+10.000,8D,A1B2C3,X,1,1,1,1,37.7,-122.4,0000\n');
    ck(only.length === 1 && only[0].t === 10000, 'a log made before the clock was set replays');
  }
  handleLine('W (1234) CLASS: SD reopen failed: /sdcard/logs/adsb_boot00000650.csv (errno=5: I/O error)');
  ck(sdAdsb.err === 'lost', 'ADS-B SD log lost on "SD reopen failed": ' + JSON.stringify(sdAdsb));
  handleLine('W (1235) MESHY: SD flush: cannot reopen /sdcard/logs/mesh_boot00000650.csv (5 consecutive, errno=5: I/O error)');
  ck(sdMeshy.err === 'lost', 'Meshtastic SD log lost on "cannot reopen": ' + JSON.stringify(sdMeshy));

  // --- sendCmd's hard limit no longer depends on inactMs ---
  ck(!/Math\.max\(inactMs\*3/.test(sendCmd.toString()) && /Math\.max\(cmdInactivityMs\*3,15000\)/.test(sendCmd.toString()), 'sendCmd hard limit from cmdInactivityMs');

  __say('check_page_inject: ' + n + ' checks, ' + failed + ' failed');
  __result.failed = failed;
})();
`;
const __result = { failed: -1 };
const run = new Function(...names, '__result', 'els', '__say', page + '\n' + checks);
run(...values, __result, els, say);
exit(__result.failed === 0 ? 0 : 1);
