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
    this.routes = Object.assign({ discovery: 'api/status', status: 'api/status', catalog: 'api/catalog', thumbnail: 'api/thumbnail', original: 'api/original', processed: 'api/processed', presets: 'api/presets', rotation: 'api/rotation', settings: 'api/settings' }, options.routes || {});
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
  FetchAdapter.prototype.discovery = function (context) { return this._get(this.routes.discovery, null, context && context.signal); };
  FetchAdapter.prototype.status = function (context) { return this._get(this.routes.status, null, context && context.signal); };
  FetchAdapter.prototype.catalog = function (context) { return this._get(this.routes.catalog, null, context && context.signal); };
  FetchAdapter.prototype.thumbnail = function (item, context) { return this._get(this.routes.thumbnail, { id: item.id }, context && context.signal); };
  FetchAdapter.prototype.original = function (item, context) { return this._get(this.routes.original, { id: item.id }, context && context.signal); };
  FetchAdapter.prototype.processed = function (item, context) { return this._get(this.routes.processed, { id: item.id }, context && context.signal); };
  FetchAdapter.prototype.presets = function (context) { return this._get(this.routes.presets, null, context && context.signal); };
  FetchAdapter.prototype.rotation = function (context) { return this._get(this.routes.rotation, null, context && context.signal); };
  FetchAdapter.prototype.settings = function (context) { return this._get(this.routes.settings, null, context && context.signal); };
  FetchAdapter.prototype.retryRead = function (context) { return this.status(context); };
  FetchAdapter.prototype.reconnect = function (attempt, context) { return this.status(context).then(function (status) { return status && (status.connected === true || status.available === true || status.state === 'idle'); }); };
  return { FetchAdapter: FetchAdapter };
});
