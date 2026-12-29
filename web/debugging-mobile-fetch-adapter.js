/* Explicitly injected, same-origin read-only adapter for later integration. */
(function (root, factory) {
  if (typeof module !== 'undefined' && module.exports) module.exports = factory();
  else root.MyloMobileFetchAdapter = factory();
})(typeof globalThis === 'undefined' ? this : globalThis, function () {
  'use strict';
  function FetchAdapter(options) {
    options = options || {};
    if (typeof options.fetch !== 'function') throw new TypeError('A fetch implementation must be injected');
    this.fetch = options.fetch;
    const origin = options.origin || (typeof location !== 'undefined' ? location.origin : 'http://localhost');
    this.baseUrl = new URL(options.baseUrl || '/', origin);
    if (!this.baseUrl.pathname.endsWith('/')) this.baseUrl.pathname += '/';
    this.timeoutMs = options.timeoutMs || 3000;
    this.routes = Object.assign({ discovery: 'api/state', status: 'api/state', catalog: 'api/state', thumbnail: 'api/thumb/', original: 'api/photo/', processed: null, presets: 'api/state', rotation: null, settings: 'api/state' }, options.routes || {});
    if (this.baseUrl.origin !== new URL(origin).origin) throw new Error('CROSS_ORIGIN_BLOCKED');
  }
  FetchAdapter.prototype._get = async function (route, params, signal) {
    const url = new URL(route, this.baseUrl);
    const basePath = this.baseUrl.pathname.endsWith('/') ? this.baseUrl.pathname : this.baseUrl.pathname + '/';
    if (url.origin !== this.baseUrl.origin || !(url.pathname === this.baseUrl.pathname || url.pathname.startsWith(basePath))) throw new Error('CROSS_ORIGIN_BLOCKED');
    Object.keys(params || {}).forEach(function (key) { url.searchParams.set(key, String(params[key])); });
    const controller = new AbortController();
    const timeout = setTimeout(function () { controller.abort(); }, this.timeoutMs);
    if (signal) signal.addEventListener('abort', function () { controller.abort(); }, { once: true });
    try {
      const response = await this.fetch(url.href, { method: 'GET', credentials: 'same-origin', cache: 'no-store', redirect: 'error', signal: controller.signal, headers: { Accept: 'application/json' } });
      if (!response.ok) throw Object.assign(new Error('Read request failed with HTTP ' + response.status), { code: 'HTTP_' + response.status });
      return await response.json();
    } finally { clearTimeout(timeout); }
  };
  FetchAdapter.prototype.discovery = function (context) { return this._get(this.routes.discovery, null, context && context.signal).then(function (state) { return { available: true, transport: 'firmware-fetch', read_only: true, state: state }; }); };
  FetchAdapter.prototype.status = function (context) { return this._get(this.routes.status, null, context && context.signal).then(function (state) { return { available: true, connected: true, state: state }; }); };
  FetchAdapter.prototype.catalog = function (context) { return this._get(this.routes.catalog, null, context && context.signal).then(function (state) { var items = (state.photos || []).map(function (photo) { return { id: photo.name, name: photo.name, bytes: photo.size || 0 }; }); return { count: items.length, items: items }; }); };
  FetchAdapter.prototype._readPhoto = function (route, item, context) {
    var url = new URL(route + encodeURIComponent(item.name), this.baseUrl);
    var controller = new AbortController(); var timer = setTimeout(function () { controller.abort(); }, this.timeoutMs);
    if (context && context.signal) context.signal.addEventListener('abort', function () { controller.abort(); }, { once: true });
    return this.fetch(url.href, { method: 'GET', credentials: 'same-origin', cache: 'no-store', redirect: 'error', signal: controller.signal }).then(function (response) {
      if (!response.ok) throw Object.assign(new Error('Image request failed with HTTP ' + response.status), { code: 'HTTP_' + response.status });
      return response.blob().then(async function (blob) {
        var value = { id: item.id, name: item.name, bytes: blob.size, read_only: true, content_type: blob.type || 'image/jpeg' };
        if (typeof crypto === 'undefined' || !crypto.subtle || typeof blob.arrayBuffer !== 'function') return Object.assign(value, { checked: false, valid: false, hash_error: 'WEBCRYPTO_UNAVAILABLE' });
        var digest = await crypto.subtle.digest('SHA-256', await blob.arrayBuffer());
        value.sha256 = Array.prototype.map.call(new Uint8Array(digest), function (byte) { return byte.toString(16).padStart(2, '0'); }).join('');
        value.checked = true; value.valid = false; value.hash_reference_available = false;
        return value;
      });
    }).finally(function () { clearTimeout(timer); });
  };
  FetchAdapter.prototype.thumbnail = function (item, context) { return this._readPhoto(this.routes.thumbnail, item, context); };
  FetchAdapter.prototype.original = function (item, context) { return this._readPhoto(this.routes.original, item, context); };
  FetchAdapter.prototype.processed = function () { return Promise.resolve({ blocked: true, reason: 'PROCESSED_ROUTE_UNAVAILABLE' }); };
  FetchAdapter.prototype.presets = function (context) { return this._get(this.routes.presets, null, context && context.signal).then(function (state) { return { names: (state.recipes || []).map(function (recipe) { return recipe.name || recipe; }), read_only: true }; }); };
  FetchAdapter.prototype.rotation = function () { return Promise.resolve({ blocked: true, reason: 'ROTATION_IS_CLIENT_OBSERVATION' }); };
  FetchAdapter.prototype.settings = function (context) { return this._get(this.routes.settings, null, context && context.signal).then(function (state) { return { readable: Boolean(state.settings), mutable: false, settings: state.settings || null }; }); };
  FetchAdapter.prototype.retryRead = function (context) { return this.status(context); };
  FetchAdapter.prototype.reconnect = function (attempt, context) { return this.status(context).then(function (status) { return status && (status.connected === true || status.available === true || status.state === 'idle'); }); };
  return { FetchAdapter: FetchAdapter };
});
