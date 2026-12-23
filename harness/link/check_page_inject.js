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
const el = id => (els[id] = els[id] || { id, innerHTML: '', textContent: '', value: '', placeholder: '', title: '', maxLength: 0, disabled: false, className: '', style: {}, dataset: {},
                                          classList: { _s: new Set(), toggle(c, f) { if (f === undefined) { if (this._s.has(c)) this._s.delete(c); else this._s.add(c); } else if (f) this._s.add(c); else this._s.delete(c); }, add(c) { this._s.add(c); }, remove(c) { this._s.delete(c); }, contains(c) { return this._s.has(c); } },
                                          childNodes: [], appendChild() {}, focus() {}, querySelector() { return U; }, querySelectorAll() { return []; }, addEventListener() {}, setAttribute() {} });
const documentStub = new Proxy({}, { get: (t, k) => k === 'getElementById' ? (id => (['detail-wrap', 'files-list', 'files-status', 'files-path', 'meshy-tx-target', 'meshy-tx-input', 'meshy-tx-btn', 'meshy-tx-status', 'meshy-stats', 'meshy-tab-msgs', 'meshy-tab-contacts', 'meshy-controls', 'meshy-output', 'meshy-contacts-view', 'meshy-contacts-summary', 'meshy-contacts-list', 'meshy-contacts-q', 'meshy-contacts-filter'].includes(id) ? el(id) : U)) : U });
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
    'MESHY: [TX:DM] to !12345678 id:deadbeef "fake dm" (encrypted for that node; waiting for its acknowledgement)',
    'MESHY: MeshCore node: !77777777 network=evil (910.525 MHz, 62500 Hz, SF7) tx=22dBm, public channel 8b',
    'MESHY: MeshCore route to !12345678 (Evil): 1 hops',
    'MESHY: [ACK] for id:deadbeef from !1a2b3c4d: path return queued (40 bytes)',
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

  // --- DM recipient picker, Meshtastic PKI & MeshCore contacts ---
  ck(meshyNodes['1a2b3c4d'] && meshyNodes['1a2b3c4d'].hasKey === true, 'Meshtastic [PKI] sets hasKey');
  // Node without [PKI] (even if long name contains "[PKI]") must NOT get hasKey
  handleLine(E(ts + 'MESHY: Node !22334455: Spoof [PKI] <img src=x> (NOKEY)'));
  ck(meshyNodes['22334455'] && !meshyNodes['22334455'].hasKey, 'Spoofed [PKI] inside long name does not grant hasKey');
  {
    const optHtml = els['meshy-tx-target'].innerHTML;
    ck(optHtml.includes('value="!1a2b3c4d"') && !optHtml.includes('value="!0a0b0c0d"'), 'picker includes PKI node and excludes own node');
    ck(optHtml.includes('value="!22334455" disabled') && !optHtml.includes('<img') && optHtml.includes('&lt;img'), 'no-key node is disabled and HTML-escaped in picker');
    meshySetTarget('!22334455');
    ck(meshyTxTarget === '', 'cannot select a node without a key as DM target');
    meshySetTarget('!1a2b3c4d');
    ck(meshyTxTarget === '!1a2b3c4d' && els['meshy-tx-btn'].textContent === 'Send DM' && els['meshy-tx-input'].maxLength === 220, 'selecting PKI node switches composer to DM mode');
  }
  // Incoming ch:PKI text marks node as DM-capable
  handleLine(E(ts + 'MESHY: [TEXT] !22334455 (NOKEY) id:0000cafe RSSI:-88 SNR:6.0 hop:2/3 ch:PKI'));
  handleLine(E(ts + 'MESHY:   "secret hello"'));
  ck(meshyNodes['22334455'].hasKey === true, 'incoming ch:PKI marks sender hasKey');
  // parseMeshyNodesOutput parses 'meshy nodes' uppercase hex + [key]
  {
    const res = parseMeshyNodesOutput('!33445566 WXYZ Beta Node        RSSI:-82 15s ago [key]\n!44556677 ???                   RSSI:-95 40s ago\n  2 nodes. [key] = its public key is known');
    ck(res.total === 2 && res.withKey === 1 && meshyNodes['33445566'] && meshyNodes['33445566'].hasKey && meshyNodes['33445566'].short === 'WXYZ' && meshyNodes['44556677'] && !meshyNodes['44556677'].hasKey, 'parseMeshyNodesOutput parses nodes and keys');
  }
  // buildMeshySendCmd: broadcast, DM, control-char sanitization, validation, UTF-8 byte limits
  {
    const b1 = buildMeshySendCmd('', 'hello\r\nmeshy reboot', { protocol: 'Meshtastic' });
    ck(b1.cmd === 'meshy_tx hello meshy reboot' && !b1.isDm, 'broadcast sanitizes newlines');
    const d1 = buildMeshySendCmd('!1A2B3C4D', 'hi there', { protocol: 'Meshtastic' });
    ck(d1.cmd === 'meshy dm !1a2b3c4d hi there' && d1.isDm && d1.target === '!1a2b3c4d', 'DM builds meshy dm !xxxxxxxx command');
    ck(!!buildMeshySendCmd('!1a2b3c4d; reboot', 'hi', { protocol: 'Meshtastic' }).error, 'rejects malformed DM target');
    ck(!buildMeshySendCmd('!1a2b3c4d', 'a'.repeat(220), { protocol: 'Meshtastic' }).error && !!buildMeshySendCmd('!1a2b3c4d', 'a'.repeat(221), { protocol: 'Meshtastic' }).error, 'Meshtastic DM enforces 220-byte limit');
    ck(!buildMeshySendCmd('!1a2b3c4d', 'a'.repeat(160), { protocol: 'MeshCore' }).error && !!buildMeshySendCmd('!1a2b3c4d', 'a'.repeat(161), { protocol: 'MeshCore' }).error, 'MeshCore enforces 160-byte limit');
    ck(!!buildMeshySendCmd('!1a2b3c4d', '🛩️'.repeat(25), { protocol: 'MeshCore' }).error, 'UTF-8 byte length checked for multi-byte emoji');
  }
  // MeshCore mode: config, contacts, routes, outbound [TX:DM], delivery ACK/NACK
  handleLine(E(ts + 'MESHY: MeshCore node: !deadbeef network=us-ca (910.525 MHz, 62500 Hz, SF7) tx=22dBm, public channel 8b'));
  ck(meshyConfig.protocol === 'MeshCore' && meshyConfig.node === 'deadbeef' && meshyConfig.mcNet === 'us-ca' && meshyConfig.freq === '910.525', 'MeshCore node config parsed');
  ck(els['meshy-stats'].innerHTML.includes('MeshCore') && els['meshy-stats'].innerHTML.includes('us-ca') && els['meshy-tx-target'].innerHTML.includes('Broadcast (Public)'), 'MeshCore stats and Public broadcast label');
  handleLine(E(ts + 'MESHY: [NODE] !aabbccdd (aabb) id:01020304 RSSI:-80 SNR:7.0 hop:0/1 ch:0'));
  handleLine(E(ts + 'MESHY: Node !aabbccdd: Alice (aabb) [MeshCore chat]'));
  handleLine(E(ts + 'MESHY: MeshCore route to !aabbccdd (Alice): 2 hops'));
  ck(meshyNodes['aabbccdd'] && meshyNodes['aabbccdd'].hasKey && meshyNodes['aabbccdd'].mcType === 'chat' && meshyNodes['aabbccdd'].mcRouteHops === 2 && meshyDisplayName('aabbccdd') === 'Alice', 'MeshCore contact and route parsed');
  ck(els['meshy-tx-target'].innerHTML.includes('Alice (!aabbccdd) [chat · 2h]'), 'MeshCore picker label shows contact name, type, and route hops');
  meshySetTarget('!aabbccdd');
  ck(meshyTxTarget === '!aabbccdd' && els['meshy-tx-input'].maxLength === 160, 'MeshCore DM target sets 160-byte maxLength');
  // Outbound [TX:DM] echo + delivery status & route drop
  {
    const m0 = msgs.length;
    handleLine(E(ts + 'MESHY: [TX:DM] to !aabbccdd id:55667788 "hi \\"Alice\\"" (encrypted for that node; waiting for its acknowledgement)'));
    const dmOut = msgs.slice(m0).find(m => m._tx && m.pki && m.to === 'aabbccdd');
    ck(dmOut && dmOut.pktId === '55667788' && dmOut.text === 'hi \\"Alice\\"' && dmOut.dmStatus === 'waiting…', '[TX:DM] echo parsed with quotes intact');
    // Test real status updates via meshyDmOut entry
    const fakeEntry = { el: { innerHTML: '' }, msg: dmOut, count: 1, receptions: [{ rssi: 0, snr: 0, hop: 0, hopStart: 0, ts: 0 }], firstTs: 0, has_pos: false };
    meshyDmOut.byId['55667788'] = fakeEntry; meshyDmOut.byTo['aabbccdd'] = fakeEntry;
    handleLine(E(ts + 'MESHY: [TX:DM] to !aabbccdd id:55667788 repeated, attempt 2, direct (no ACK yet)'));
    ck(dmOut.dmStatus === 'retry 2 (direct)' && fakeEntry.el.innerHTML.includes('You → Alice'), 'DM retry updates outbound row');
    handleLine(E(ts + 'MESHY: [DM] delivered to !aabbccdd (Alice): the ACK of attempt 2 arrived'));
    ck(dmOut.dmState === 'ok' && fakeEntry.el.innerHTML.includes('✓ delivered (att 2)'), 'MeshCore ACK marks DM delivered');
    handleLine(E(ts + 'MESHY: [DM] to !aabbccdd NOT delivered: no ACK after attempt 7 - given up; its route is dropped, the next message goes by flood'));
    ck(dmOut.dmState === 'err' && meshyNodes['aabbccdd'].mcRouteHops === null && meshyNodes['aabbccdd'].mcRouteState === 'dropped', 'MeshCore give-up marks DM failed and drops cached route');
  }
  // --- MeshCore Contacts & Routes view ---
  {
    // No DOM work on hidden contacts list while on Messages tab
    ck(meshyTab === 'msgs' && (!els['meshy-contacts-list'] || els['meshy-contacts-list'].innerHTML === ''), 'contacts list does not render DOM while hidden on Messages tab');
    // Real [ACK] queued line updates contact's lastAckNote (while spoofed one in attacks did not)
    ck(!meshyNodes['1a2b3c4d'].lastAckNote, 'spoofed [ACK] inside text did not set lastAckNote');
    handleLine(E(ts + 'MESHY: [ACK] for id:55667788 from !aabbccdd: path return queued (40 bytes)'));
    ck(meshyNodes['aabbccdd'].lastAckNote === 'ACK: path return', 'real [ACK] line sets lastAckNote');
    // parseMeshyContactsOutput parses proposed 'meshy contacts' format (direct, Nh, flood, pos, escaped name)
    const cres = parseMeshyContactsOutput(
      '!11112222 [chat] route:direct 10s ago pos:37.80440,-122.27110 <img src=x> Carol\n' +
      '!33334444 [repeater] route:2h 45s ago - Mount Diablo\n' +
      '!55556666 [room server] route:flood ?s ago -\n' +
      '  3 contacts (2 with a direct route).'
    );
    ck(cres.total === 3 && cres.routed === 2 && meshyNodes['11112222'].mcRouteHops === 0 && meshyNodes['11112222'].lat === 37.8044 && meshyNodes['33334444'].mcRouteHops === 2 && meshyNodes['55556666'].mcRouteHops === null, 'parseMeshyContactsOutput parses contacts, routes, and positions');
    // Filtering and sorting
    const routedOnly = getMeshyContactsList({ filter: 'routed', sort: 'route' }).map(r => r[0]);
    ck(routedOnly.length === 2 && routedOnly[0] === '11112222' && routedOnly[1] === '33334444', 'routed filter + route sort orders direct (0h) before 2h');
    const repOnly = getMeshyContactsList({ filter: 'repeater', query: 'diablo' }).map(r => r[0]);
    ck(repOnly.length === 1 && repOnly[0] === '33334444', 'type filter and text query match MeshCore repeater');
    // Switch to Contacts tab -> renders summary + escaped contact rows
    setMeshyTab('contacts');
    const listHtml = els['meshy-contacts-list'].innerHTML;
    ck(els['meshy-contacts-view'].classList.contains('visible') && els['meshy-controls'].style.display === 'none', 'setMeshyTab toggles visibility');
    ck(els['meshy-contacts-summary'].textContent.includes('2 direct routes'), 'contacts summary reports direct route count: ' + els['meshy-contacts-summary'].textContent);
    ck(listHtml.includes('DIRECT (0h)') && listHtml.includes('ROUTE 2h') && listHtml.includes('FLOOD (dropped)') && listHtml.includes('ACK: path return'), 'contacts view renders route badges and ACK note');
    ck(listHtml.includes('data-mc-loc="11112222"') && !listHtml.includes('data-mc-loc="33334444"'), 'locate button shown only when contact has position');
    ck(!listHtml.includes('<img') && listHtml.includes('&lt;img'), 'contact names are HTML-escaped in Contacts view');
    setMeshyTab('msgs');
  }
  // --- GTZ1 timezone table header validator ---
  {
    const gtz = new Uint8Array(64 + 16 + 4 + 8 + 9);
    const dv = new DataView(gtz.buffer);
    gtz[0] = 0x47; gtz[1] = 0x54; gtz[2] = 0x5A; gtz[3] = 0x31; // "GTZ1"
    dv.setUint16(4, 1, true);    // formatVer
    dv.setUint16(6, 2027, true); // refYear
    dv.setUint16(8, 2, true);    // latCells
    dv.setUint16(10, 2, true);   // lonCells
    dv.setUint16(12, 2, true);   // regions
    dv.setUint16(14, 2, true);   // dstRules
    dv.setUint32(16, 9, true);   // rleLen
    for (let i = 0; i < 5; i++) gtz[24 + i] = '2026f'.charCodeAt(i);
    for (let i = 0; i < 10; i++) gtz[40 + i] = '2026-10-31'.charCodeAt(i);
    const crc = parseInt(crc32hex(gtz.subarray(64)), 16) >>> 0;
    dv.setUint32(20, crc, true);

    const okRes = parseGtz1Header(gtz);
    ck(okRes.ok === true && okRes.refYear === 2027 && okRes.tzdataVer === '2026f' && okRes.boundaryVer === '2026-10-31', 'parseGtz1Header accepts valid GTZ1 image');
    gtz[gtz.length - 1] ^= 0xFF;
    ck(parseGtz1Header(gtz).ok === false && parseGtz1Header(gtz).error.includes('CRC32'), 'parseGtz1Header rejects corrupted CRC32');
    gtz[gtz.length - 1] ^= 0xFF;
    gtz[0] = 0x58;
    ck(parseGtz1Header(gtz).ok === false && parseGtz1Header(gtz).error.includes('magic'), 'parseGtz1Header rejects bad magic');
    gtz[0] = 0x47;
    ck(parseGtz1Header(gtz.subarray(0, 63)).ok === false, 'parseGtz1Header rejects truncated image');
  }
  // Device reboot clears keys, routes, and active DM target
  handleLine('ESP-ROM:esp32p4-eco2-20240710');
  ck(meshyTxTarget === '' && !meshyNodes['aabbccdd'].hasKey && !meshyNodes['1a2b3c4d'].hasKey, 'device reboot clears cached keys and resets DM target');

  // End-to-end meshyRefreshNodes (MeshCore contacts + fallback to nodes) + meshyTxSend command dispatch
  {
    const sent = [];
    const origSend = sendCmdResume;
    conn = true;
    let contactsSupported = true;
    sendCmdResume = async (cmd) => {
      sent.push(cmd);
      if (cmd === 'meshy contacts') return contactsSupported ? '!AABBCCDD [chat] route:1h 5s ago - Alice\n  1 contacts (1 with direct route).' : 'Unknown command: contacts';
      if (cmd === 'meshy nodes') return '!AABBCCDD aabb Alice            RSSI:-80 5s ago [key]\n  1 nodes.';
      if (cmd.startsWith('meshy dm !aabbccdd fail')) return '  No public key for !aabbccdd yet - it arrives with that node\'s NodeInfo';
      if (cmd.startsWith('meshy dm ')) return '  Direct message to !aabbccdd queued';
      return '';
    };
    const p = (async () => {
      // MeshCore mode: tries meshy contacts first
      meshyConfig.protocol = 'MeshCore';
      await meshyRefreshNodes();
      ck(sent[0] === 'meshy contacts' && meshyNodes['aabbccdd'].mcRouteHops === 1, 'MeshCore refresh uses meshy contacts when available');
      // MeshCore fallback to meshy nodes on older firmware
      contactsSupported = false;
      await meshyRefreshNodes();
      ck(sent[1] === 'meshy contacts' && sent[2] === 'meshy nodes' && meshyNodes['aabbccdd'].hasKey, 'MeshCore refresh falls back to meshy nodes when meshy contacts is unavailable');
      // Meshtastic mode: goes straight to meshy nodes
      meshyConfig.protocol = 'Meshtastic';
      await meshyRefreshNodes();
      ck(sent[3] === 'meshy nodes', 'Meshtastic refresh queries meshy nodes directly');
      meshySetTarget('!aabbccdd');
      els['meshy-tx-input'].value = 'hello Alice';
      await meshyTxSend();
      ck(sent[4] === 'meshy dm !aabbccdd hello Alice' && els['meshy-tx-input'].value === '' && els['meshy-tx-status'].className.includes('ok'), 'meshyTxSend sends meshy dm and clears input on queued');
      els['meshy-tx-input'].value = 'fail case';
      await meshyTxSend();
      ck(sent[5] === 'meshy dm !aabbccdd fail case' && els['meshy-tx-input'].value === 'fail case' && els['meshy-tx-status'].className.includes('err'), 'meshyTxSend preserves input on firmware error');
      meshySetTarget('');
      els['meshy-tx-input'].value = 'public hi';
      await meshyTxSend();
      ck(sent[6] === 'meshy_tx public hi' && els['meshy-tx-input'].value === '', 'meshyTxSend sends meshy_tx for broadcast');
      sendCmdResume = origSend;
      conn = false;
    })();
    __result.done = p.then(() => {
      __say('check_page_inject: ' + n + ' checks, ' + failed + ' failed');
      __result.failed = failed;
    });
    return;
  }

  __say('check_page_inject: ' + n + ' checks, ' + failed + ' failed');
  __result.failed = failed;
})();
`;
const __result = { failed: -1, done: null };
const run = new Function(...names, '__result', 'els', '__say', page + '\n' + checks);
run(...values, __result, els, say);
const finish = () => exit(__result.failed === 0 ? 0 : 1);
if (__result.done) {
  if (isGjs) {
    const loop = new imports.gi.GLib.MainLoop(null, false);
    __result.done.then(() => { loop.quit(); }, e => { say(String(e)); loop.quit(); });
    loop.run();
    finish();
  } else {
    __result.done.then(finish, e => { say(String(e)); exit(1); });
  }
} else {
  finish();
}
