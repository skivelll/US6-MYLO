/* MYLO mobile diagnostics. Dependency-free browser implementation of diag.v1. */
(function (root, factory) {
  if (typeof module !== 'undefined' && module.exports) module.exports = factory();
  else root.MyloMobileDiagnostic = factory();
})(typeof globalThis === 'undefined' ? this : globalThis, function () {
  'use strict';

  const STATUS = ['pending', 'running', 'passed', 'failed', 'manual_required', 'skipped', 'cancelled', 'timed_out', 'blocked'];
  const CATEGORIES = ['api', 'browser', 'manual', 'hardware'];
  const EVIDENCE = ['host', 'browser', 'hardware'];
  const SAFE_STEP_IDS = [
    'site.available', 'api.available', 'catalog.read', 'gallery.large', 'thumbnails.read',
    'original.read', 'processed.read', 'requests.sequential', 'integrity.read', 'speed.read',
    'request.retry', 'reconnect.synthetic', 'presets.read', 'rotation.read',
    'settings.read', 'touch.manual', 'ios.download.manual', 'safari.reconnect.manual'
  ];

  const STEP_DEFS = [
    ['site.available', 'Доступность сайта', 'Проверяем, что страница загружена.', 'browser', 'browser', 'Страница доступна без внешних ресурсов.'],
    ['api.available', 'Доступность API', 'Выполняем безопасный запрос состояния.', 'api', 'browser', 'API отвечает без изменения данных.'],
    ['catalog.read', 'Получение каталога', 'Читаем список фотографий в режиме только для чтения.', 'api', 'browser', 'Каталог получен без изменения данных.'],
    ['gallery.large', 'Большая галерея', 'Проверяем каталог с несколькими элементами.', 'api', 'browser', 'Все элементы синтетического каталога доступны.'],
    ['thumbnails.read', 'Миниатюры', 'Проверяем чтение миниатюр.', 'api', 'browser', 'Миниатюры имеют ожидаемый размер и SHA.'],
    ['original.read', 'Оригинал', 'Открываем оригинальный JPEG только для чтения.', 'api', 'browser', 'Оригинал читается и сохраняет целостность.'],
    ['processed.read', 'Обработанное изображение', 'Открываем обработанный вариант только для чтения.', 'api', 'browser', 'Обработанное изображение читается.'],
    ['requests.sequential', 'Последовательные запросы', 'Повторяем чтение без параллельной нагрузки.', 'api', 'browser', 'Последовательные запросы завершаются в порядке.'],
    ['integrity.read', 'Данные для проверки целостности', 'Проверяем, доступны ли байты для независимого SHA-расчёта.', 'api', 'browser', 'Если fixture содержит только метаданные, это явно отражено и SHA не заявляется как проверенный.'],
    ['speed.read', 'Скорость чтения', 'Измеряем время безопасного чтения.', 'api', 'browser', 'Время чтения записано в отчёт.'],
    ['request.retry', 'Повтор запроса', 'Повторяем безопасный запрос после синтетической ошибки.', 'api', 'browser', 'Повтор завершился без изменения данных.'],
    ['reconnect.synthetic', 'Reconnect flow', 'Проверяем ограниченное восстановление соединения.', 'api', 'browser', 'Восстановление ограничено двумя попытками.'],
    ['presets.read', 'Пресеты', 'Читаем список пресетов без сохранения изменений.', 'api', 'browser', 'Пресеты доступны только для чтения.'],
    ['rotation.read', 'Поворот', 'Проверяем доступные направления просмотра.', 'api', 'browser', 'Повороты перечислены без записи изображения.'],
    ['settings.read', 'Настройки', 'Читаем безопасное представление настроек.', 'api', 'browser', 'Настройки не изменяются.'],
    ['touch.manual', 'Touch targets', 'Владелец проверяет удобство кнопок на узком экране.', 'manual', 'browser', 'Наблюдение внесено владельцем.'],
    ['ios.download.manual', 'Скачивание в iOS', 'Владелец проверяет системное скачивание и сохранение.', 'manual', 'hardware', 'Результат iOS отмечен вручную.'],
    ['safari.reconnect.manual', 'Safari после потери Wi-Fi', 'Владелец временно теряет Wi-Fi и проверяет восстановление Safari.', 'manual', 'hardware', 'Результат Safari отмечен вручную.']
  ];

  function now() { return new Date().toISOString(); }
  function id() { return 'mobile-' + Date.now().toString(36) + '-' + Math.random().toString(36).slice(2, 8); }
  function clone(value) { return JSON.parse(JSON.stringify(value)); }
  function redact(value) {
    if (value === null || typeof value === 'string' || typeof value === 'number' || typeof value === 'boolean') {
      if (typeof value === 'string' && /(token|password|cookie|secret|command|file:|\\\\|\/Users\/|C:\\)/i.test(value)) return '[redacted]';
      return value;
    }
    if (Array.isArray(value)) return value.map(redact);
    if (typeof value === 'object') {
      const out = {};
      Object.keys(value).forEach(function (key) {
        out[key] = /(token|password|cookie|secret|command|path)/i.test(key) ? '[redacted]' : redact(value[key]);
      });
      return out;
    }
    return '[redacted]';
  }
  function step(def) {
    return { id: def[0], title: def[1], description: def[2], category: def[3], evidence: def[4], expected: def[5], actual: '', status: 'pending', started_at: null, finished_at: null, duration_ms: null, error_code: null, error_message: null, manual_instruction: def[3] === 'manual' ? def[2] : null, manual_confirmation: null, retryable: def[3] !== 'manual' || def[0] !== 'safari.reconnect.manual', destructive: false, requires_hardware: def[4] === 'hardware', evidence_data: {}, attempts: [], read_only: true, idempotent: true };
  }

  function diagnosticGate(env) {
    env = env || (typeof window !== 'undefined' ? window : {});
    return env.MYLO_DIAGNOSTIC_BUILD === true || (env.MYLO_DEVELOPMENT === true && env.location && typeof URLSearchParams !== 'undefined' && new URLSearchParams(env.location.search).get('diagnostic') === '1');
  }

  function SyntheticAdapter() { this.connected = true; this.reconnects = 0; this.retryReads = 0; this.catalogData = [{ id: 'MYLO_000001', name: 'MYLO_000001.JPG', bytes: 1200 }, { id: 'MYLO_000002', name: 'MYLO_000002.JPG', bytes: 1300 }, { id: 'MYLO_000003', name: 'MYLO_000003.JPG', bytes: 1400 }]; }
  SyntheticAdapter.prototype.discovery = function () { return { available: true, transport: 'synthetic', read_only: true }; };
  SyntheticAdapter.prototype.status = function () { return { state: 'idle', connected: this.connected }; };
  SyntheticAdapter.prototype.catalog = function () { return { count: this.catalogData.length, items: clone(this.catalogData) }; };
  SyntheticAdapter.prototype.thumbnail = function (item) { return { id: item.id, bytes: 240, sha256: 'synthetic-thumb-' + item.id }; };
  SyntheticAdapter.prototype.original = function (item) { return { id: item.id, bytes: item.bytes, sha256: 'synthetic-original-' + item.id }; };
  SyntheticAdapter.prototype.processed = function (item) { return { id: item.id, bytes: item.bytes + 40, sha256: 'synthetic-processed-' + item.id }; };
  SyntheticAdapter.prototype.presets = function () { return { names: ['clean', 'warm', 'mono'] }; };
  SyntheticAdapter.prototype.rotation = function () { return { values: [0, 90, 180, 270] }; };
  SyntheticAdapter.prototype.settings = function () { return { readable: true, mutable: false }; };
  SyntheticAdapter.prototype.reconnect = function (attempt) { this.reconnects += 1; this.connected = attempt >= 2; return this.connected; };
  SyntheticAdapter.prototype.retryRead = function () { this.retryReads += 1; if (this.retryReads === 1) return Promise.reject(Object.assign(new Error('Synthetic transient read failure'), { code: 'SYNTHETIC_TRANSIENT' })); return Promise.resolve({ recovered: true, attempt: this.retryReads, read_only: true }); };

  function Runner(options) {
    options = options || {};
    this.adapter = options.adapter || new SyntheticAdapter();
    this.timeoutMs = options.timeoutMs || 3000;
    this.reconnectLimit = options.reconnectLimit || 2;
    this.onUpdate = typeof options.onUpdate === 'function' ? options.onUpdate : function () {};
    this.steps = STEP_DEFS.map(step);
    this.active = false; this.stopRequested = false; this.manualWait = null; this.resource = false; this.inFlight = 0; this.cursor = 0;
    this.report = { schema: 'mylo.diagnostic.report.v1', build: { name: 'MYLO mobile diagnostics', version: 'diag.v1-mobile-host', diagnostic: true }, run_id: id(), started_at: now(), finished_at: now(), status: 'pending', steps: this.steps, manual_observations: [], errors: [], summary: { passed: 0, failed: 0, manual_required: 0, skipped: 0, cancelled: 0, timed_out: 0, blocked: 0 } };
  }
  Runner.prototype._action = async function (s, context) {
    if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' });
    const a = this.adapter, c = s.id;
    if (c === 'site.available') return await a.discovery(context);
    if (c === 'api.available') return await a.status(context);
    if (c === 'catalog.read') return await a.catalog(context);
    if (c === 'gallery.large' || c === 'thumbnails.read') { const catalog = await a.catalog(context); if (!catalog || !Array.isArray(catalog.items) || catalog.items.length === 0) return { blocked: true, reason: 'NO_PHOTOS' }; if (c === 'gallery.large') return catalog; const values = []; for (const item of catalog.items) { if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' }); const value = await a.thumbnail(item, context); if (value && value.blocked === true) return { blocked: true, reason: value.reason || 'THUMBNAIL_UNAVAILABLE', item_id: item.id }; values.push(value); } return values; }
    if (c === 'original.read' || c === 'processed.read') {
      const catalog = await a.catalog(context);
      if (!catalog || !Array.isArray(catalog.items) || catalog.items.length === 0) return { blocked: true, reason: 'NO_PHOTOS' };
      const values = [];
      for (const item of catalog.items) {
        if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' });
        const value = await (c === 'original.read' ? a.original(item, context) : a.processed(item, context));
        if (value && value.blocked === true) return { blocked: true, reason: value.reason || 'UNSUPPORTED_OPERATION', item_id: item.id };
        values.push(value);
      }
      return values;
    }
    if (c === 'requests.sequential') { const catalog = await a.catalog(context); if (!catalog || !Array.isArray(catalog.items) || catalog.items.length === 0) return { blocked: true, reason: 'NO_PHOTOS' }; const ids = []; for (const item of catalog.items) { if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' }); const value = await a.thumbnail(item, context); if (value && value.blocked === true) return { blocked: true, reason: value.reason || 'THUMBNAIL_UNAVAILABLE', item_id: item.id }; ids.push(value.id); } return ids; }
    if (c === 'integrity.read') {
      const catalog = await a.catalog(context);
      if (!catalog || !Array.isArray(catalog.items) || catalog.items.length === 0) return { blocked: true, reason: 'NO_PHOTOS' };
      const original = await a.original(catalog.items[0], context);
      if (original && original.blocked === true) return { blocked: true, reason: original.reason || 'ORIGINAL_BYTES_UNAVAILABLE' };
      if (!original || original.checked !== true || original.valid !== true || original.hash_reference_available !== true || !/^[a-f0-9]{64}$/i.test(original.sha256 || '')) return { blocked: true, reason: original && original.checked ? 'SHA_REFERENCE_UNAVAILABLE' : 'SHA_NOT_VERIFIED', checked: Boolean(original && original.checked), valid: Boolean(original && original.valid), hash_reference_available: Boolean(original && original.hash_reference_available) };
      return { algorithm: 'sha256', valid: true, checked: true, hash_reference_available: true, sha256: original.sha256, item_id: catalog.items[0].id, source: 'firmware-original' };
    }
    if (c === 'speed.read') return { blocked: true, reason: 'HARDWARE_SPEED_UNAVAILABLE', source: 'no-device-measurement' };
    if (c === 'request.retry') { const attempts = []; let lastError; for (let n = 1; n <= 2; n += 1) { if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' }); try { const result = await a.retryRead(context); attempts.push({ attempt: n, status: 'passed' }); return { attempts: attempts, result: result }; } catch (error) { lastError = error; attempts.push({ attempt: n, status: 'failed', error_code: error.code || 'READ_ERROR' }); } } throw Object.assign(lastError || new Error('Retry exhausted'), { code: 'RETRY_EXHAUSTED', evidence_data: { attempts: attempts } }); }
    if (c === 'reconnect.synthetic') { const attempts = []; for (let n = 1; n <= this.reconnectLimit; n += 1) { if (context.signal.aborted) throw Object.assign(new Error('Cancelled'), { code: 'CANCELLED' }); const connected = await a.reconnect(n, context); attempts.push({ attempt: n, connected: connected }); if (connected) return { reconnect_attempts: attempts }; } throw Object.assign(new Error('Reconnect exhausted'), { code: 'RECONNECT_EXHAUSTED', evidence_data: { reconnect_attempts: attempts } }); }
    if (c === 'presets.read') return await a.presets(context);
    if (c === 'rotation.read') return await a.rotation(context);
    if (c === 'settings.read') return await a.settings(context);
    return null;
  };
  Runner.prototype._notify = function () { try { this.onUpdate(this.report); } catch (_) {} };
  Runner.prototype._manual = function (s) { this.manualWait = s.id; s.status = 'manual_required'; s.actual = 'Ожидается явное подтверждение владельца.'; s.started_at = now(); this._notify(); return s; };
  Runner.prototype._runStep = async function (s) {
    if (this.stopRequested) { s.status = 'cancelled'; return; }
    if (s.requires_hardware) { s.status = 'blocked'; s.actual = 'Требуется аппаратная проверка; host/browser runner не может её подтвердить.'; s.error_code = 'HARDWARE_REQUIRED'; s.started_at = now(); s.finished_at = now(); this._notify(); return; }
    if (s.category === 'manual') { this._manual(s); return; }
    s.status = 'running'; s.started_at = now(); const started = Date.now();
    this._notify();
    let timer;
    const controller = new AbortController();
    this.currentController = controller;
    try {
      const context = { signal: controller.signal };
      const action = Promise.resolve(this._action(s, context));
      this.inFlight += 1;
      let settled = false;
      const tracked = action.then(function (value) { settled = true; return value; }, function (error) { settled = true; throw error; }).finally(function () { if (settled) this.inFlight -= 1; if (!this.active && this.inFlight === 0) this.resource = false; }.bind(this));
      const timeoutMs = this.timeoutMs;
      const result = await Promise.race([tracked, new Promise(function (_, reject) { timer = setTimeout(function () { controller.abort(); reject(Object.assign(new Error('Step timeout'), { code: 'TIMEOUT' })); }, timeoutMs); })]);
      if (this.stopRequested) { s.status = 'cancelled'; s.actual = 'Остановлено после завершения текущего безопасного шага.'; }
        else if (result && result.blocked === true) { s.evidence_data = redact(result); s.actual = result.reason || 'Операция недоступна в существующем read-only API.'; s.status = 'blocked'; s.error_code = result.reason || 'UNSUPPORTED_PRODUCT_CONTRACT'; }
        else if (s.id === 'integrity.read' && (!result || result.checked !== true || result.valid !== true || result.hash_reference_available !== true || !/^[a-f0-9]{64}$/i.test(result.sha256 || ''))) { s.evidence_data = redact(result || {}); s.actual = 'SHA вычислен либо не доступен, но эталон для сверки отсутствует; целостность не подтверждена.'; s.status = 'blocked'; s.error_code = result && result.checked ? 'SHA_REFERENCE_UNAVAILABLE' : 'SHA_NOT_VERIFIED'; }
        else if (s.id === 'speed.read' && (!result || result.source !== 'hardware' || !Number.isFinite(result.duration_ms) || result.item_count < 0)) { s.evidence_data = redact(result || {}); s.actual = 'Реальное время чтения не измерено на устройстве.'; s.status = 'blocked'; s.error_code = 'HARDWARE_SPEED_UNAVAILABLE'; }
        else { s.evidence_data = redact(result || {}); s.actual = 'Проверка завершена.'; s.status = 'passed'; }
    }
    catch (e) { s.status = e.code === 'TIMEOUT' ? 'timed_out' : e.code === 'CANCELLED' || this.stopRequested ? 'cancelled' : 'failed'; s.error_code = e.code || 'STEP_ERROR'; s.error_message = redact(e.message || 'Ошибка проверки'); s.evidence_data = redact(e.evidence_data || {}); }
    finally { if (timer) clearTimeout(timer); if (this.currentController === controller) this.currentController = null; }
    s.finished_at = now(); s.duration_ms = Date.now() - started;
    this._notify();
  };
  Runner.prototype.run = async function (onlyId) {
    if (this.active || this.resource) throw new Error('RESOURCE_BUSY');
    this.active = true; this.resource = true; this.stopRequested = false; if (this.cursor === 0 && !onlyId) this.report.started_at = now(); this.report.finished_at = now(); this.report.status = 'running';
    this._notify();
    const list = onlyId ? this.steps.filter(function (s) { return s.id === onlyId; }) : this.steps.slice(this.cursor);
    if (onlyId && list.length === 0) { this.finish(); throw new Error('UNKNOWN_STEP'); }
    for (const s of list) { await this._runStep(s); if (!onlyId) this.cursor = this.steps.indexOf(s) + 1; if (this.manualWait || this.stopRequested || s.status === 'timed_out') break; }
    if (!this.manualWait) this.finish();
    else { this.active = false; if (this.inFlight === 0) this.resource = false; this.report.finished_at = now(); this.report.status = 'manual_required'; this.report.summary = {}; STATUS.slice(2).forEach(function (status) { this.report.summary[status] = this.steps.filter(function (s) { return s.status === status; }).length; }, this); }
    this._notify();
    return this.report;
  };
  Runner.prototype.finish = function () { this.active = false; if (this.inFlight === 0) this.resource = false; this.report.finished_at = now(); this.report.summary = {}; STATUS.slice(2).forEach(function (status) { this.report.summary[status] = this.steps.filter(function (s) { return s.status === status; }).length; }, this); this.report.errors = this.steps.filter(function (s) { return Boolean(s.error_code); }).map(function (s) { return s.error_code; }); const states = this.steps.map(function (s) { return s.status; }); this.report.status = this.stopRequested || states.includes('cancelled') ? 'cancelled' : states.includes('failed') || states.includes('timed_out') || states.includes('blocked') ? 'failed' : states.includes('manual_required') ? 'manual_required' : states.includes('running') ? 'running' : states.includes('pending') ? 'pending' : 'passed'; };
  Runner.prototype.stop = function () { this.stopRequested = true; if (this.currentController) this.currentController.abort(); if (this.manualWait) { const s = this.steps.find(function (x) { return x.id === this.manualWait; }, this); s.status = 'cancelled'; s.finished_at = now(); this.manualWait = null; this.finish(); } else if (!this.active) this.finish(); this._notify(); return this.report; };
  Runner.prototype._continueManual = async function () { this.active = false; this.resource = false; return this.run(); };
  Runner.prototype.confirmManual = async function (stepId) { const s = this.steps.find(function (x) { return x.id === stepId; }); if (!s || this.manualWait !== stepId) throw new Error('MANUAL_STEP_NOT_WAITING'); if (s.requires_hardware || s.evidence === 'hardware') throw new Error('HARDWARE_CONFIRMATION_UNAVAILABLE'); s.manual_confirmation = true; s.actual = 'Владелец подтвердил выполнение инструкции.'; s.evidence_data = {}; s.status = 'passed'; s.finished_at = now(); this.report.manual_observations.push(s.actual); this.manualWait = null; return this._continueManual(); };
  Runner.prototype.skipManual = async function (stepId) { const s = this.steps.find(function (x) { return x.id === stepId; }); if (!s || this.manualWait !== stepId) throw new Error('MANUAL_STEP_NOT_WAITING'); s.manual_confirmation = false; s.status = 'skipped'; s.actual = 'Пропущено владельцем.'; s.finished_at = now(); this.manualWait = null; return this._continueManual(); };
  Runner.prototype.retry = async function (stepId) { const s = this.steps.find(function (x) { return x.id === stepId; }); if (!s || !s.retryable || !s.read_only || !s.idempotent || s.destructive || !['failed', 'timed_out', 'cancelled'].includes(s.status)) throw new Error('RETRY_NOT_ALLOWED'); s.attempts.push({ status: s.status, error_code: s.error_code, error_message: s.error_message, duration_ms: s.duration_ms }); s.status = 'pending'; s.error_code = null; s.error_message = null; return this.run(stepId); };
  Runner.prototype.exportJson = function () { return JSON.stringify(redact(this.report), null, 2); };
  Runner.prototype.exportText = function () { const r = redact(this.report); return ['MYLO diagnostic report diag.v1', 'run_id: ' + r.run_id, 'build: ' + r.build.name + ' ' + r.build.version, 'status: ' + r.status, 'started_at: ' + r.started_at, 'finished_at: ' + r.finished_at, 'summary: ' + JSON.stringify(r.summary), ''].concat(r.steps.map(function (s) { return [s.id, s.status, s.duration_ms == null ? '' : s.duration_ms + ' ms', s.error_code || '', s.actual].join(' | '); })).join('\n') + '\n'; };

  function createReportFixture() { const r = new Runner(); return r.report; }
  return { STATUS: STATUS, CATEGORIES: CATEGORIES, EVIDENCE: EVIDENCE, STEP_DEFS: STEP_DEFS, SAFE_STEP_IDS: SAFE_STEP_IDS, SyntheticAdapter: SyntheticAdapter, Runner: Runner, diagnosticGate: diagnosticGate, createReportFixture: createReportFixture, redact: redact };
});
