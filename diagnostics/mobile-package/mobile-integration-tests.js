const assert = require('assert');
const fs = require('fs');
const path = require('path');
const adapter = require('./mobile-adapter.js');
const diagnostic = require('./mobile-diagnostic.js');

function response(value, type) {
  return { ok: true, status: 200, json: async () => value, blob: async () => ({ size: 12, type: type || 'image/jpeg' }) };
}

async function main() {
  const calls = [];
  const fetch = async (url) => {
    calls.push(url);
    if (url.includes('api/state')) return response({ photos: [{ name: 'MYLO_000001.JPG', size: 12 }], recipes: [{ name: 'clean' }], settings: { volume: 50 } });
    if (url.includes('api/thumb/') || url.includes('api/photo/')) return response(null);
    throw new Error('unexpected URL ' + url);
  };
  const a = new adapter.Adapter({ fetch, origin: 'http://camera.local', baseUrl: '/abc123/' });
  const state = await a.status({ signal: new AbortController().signal });
  assert.strictEqual(state.connected, true);
  const catalog = await a.catalog({ signal: new AbortController().signal });
  assert.strictEqual(catalog.items[0].name, 'MYLO_000001.JPG');
  await a.thumbnail(catalog.items[0], { signal: new AbortController().signal });
  const unsupported = await a.processed(catalog.items[0]);
  assert.strictEqual(unsupported.blocked, true);
  assert(calls.every((url) => url.startsWith('http://camera.local/abc123/')));
  assert.strictEqual(diagnostic.diagnosticGate({ MYLO_DIAGNOSTIC_BUILD: false, MYLO_DEVELOPMENT: false, location: { search: '?diagnostic=1' } }), false);
  assert.strictEqual(diagnostic.diagnosticGate({ MYLO_DIAGNOSTIC_BUILD: true }), true);
  const html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
  assert(!/<a\b/i.test(html));
  assert(html.includes('MyloFirmwareMobileAdapter'));
  console.log('PASS mobile product adapter route mapping, gate and blocked unsupported operation');
}

main().catch((error) => { console.error(error); process.exitCode = 1; });
