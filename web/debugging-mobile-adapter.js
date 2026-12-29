/* Same-origin adapter for the copied MYLO firmware web contract. */
(function (root, factory) {
  if (typeof module !== 'undefined' && module.exports) module.exports = factory();
  else root.MyloFirmwareMobileAdapter = factory();
})(typeof globalThis === 'undefined' ? this : globalThis, function () {
  'use strict';

  function Adapter(options) {
    options = options || {};
    if (typeof options.fetch !== 'function') throw new TypeError('A fetch implementation must be injected');
    this.fetch = options.fetch;
    this.baseUrl = new URL(options.baseUrl || '/', options.origin || location.origin);
    this.timeoutMs = options.timeoutMs || 3000;
  }

  Adapter.prototype._getJson = async function (path, signal) {
    const url = new URL(path.replace(/^\//, ''), this.baseUrl);
    const controller = new AbortController();
    const timeout = setTimeout(function () { controller.abort(); }, this.timeoutMs);
    if (signal) signal.addEventListener('abort', function () { controller.abort(); }, { once: true });
    try {
      const response = await this.fetch(url.href, { method: 'GET', credentials: 'same-origin', cache: 'no-store', redirect: 'error', signal: controller.signal, headers: { Accept: 'application/json' } });
      if (!response.ok) throw Object.assign(new Error('Read request failed with HTTP ' + response.status), { code: 'HTTP_' + response.status });
      return await response.json();
    } finally { clearTimeout(timeout); }
  };

  Adapter.prototype._readPhoto = async function (path, item, signal) {
    const url = new URL(path + encodeURIComponent(item.name), this.baseUrl);
    const response = await this.fetch(url.href, { method: 'GET', credentials: 'same-origin', cache: 'no-store', redirect: 'error', signal: signal });
    if (!response.ok) throw Object.assign(new Error('Image request failed with HTTP ' + response.status), { code: 'HTTP_' + response.status });
    const blob = await response.blob();
    return { id: item.id, name: item.name, bytes: blob.size, read_only: true, content_type: blob.type || 'image/jpeg' };
  };

  Adapter.prototype.status = function (context) { return this._getJson('api/state', context && context.signal).then(function (state) { return { available: true, connected: true, state: state }; }); };
  Adapter.prototype.discovery = function (context) { return this.status(context); };
  Adapter.prototype.catalog = function (context) { return this._getJson('api/state', context && context.signal).then(function (state) { return { count: (state.photos || []).length, items: (state.photos || []).map(function (photo) { return { id: photo.name, name: photo.name, bytes: photo.size || 0 }; }) }; }); };
  Adapter.prototype.thumbnail = function (item, context) { return this._readPhoto('api/thumb/', item, context && context.signal); };
  Adapter.prototype.original = function (item, context) { return this._readPhoto('api/photo/', item, context && context.signal); };
  Adapter.prototype.processed = function () { return Promise.resolve({ blocked: true, reason: 'Existing firmware contract exposes originals and thumbnails; processed selection needs a separate route contract.' }); };
  Adapter.prototype.presets = function (context) { return this._getJson('api/state', context && context.signal).then(function (state) { return { names: (state.recipes || []).map(function (recipe) { return recipe.name || recipe; }), read_only: true }; }); };
  Adapter.prototype.rotation = function () { return Promise.resolve({ blocked: true, reason: 'Rotation is a client-side diagnostic observation in the existing firmware contract.' }); };
  Adapter.prototype.settings = function (context) { return this._getJson('api/state', context && context.signal).then(function (state) { return { readable: Boolean(state.settings), mutable: false, settings: state.settings || null }; }); };
  Adapter.prototype.retryRead = function (context) { return this.status(context); };
  Adapter.prototype.reconnect = function (attempt, context) { return this.status(context).then(function (result) { return result.connected === true && attempt >= 1; }); };

  return { Adapter: Adapter };
});
