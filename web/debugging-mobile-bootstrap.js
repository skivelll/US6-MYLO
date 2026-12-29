/* Loaded only by the MYLO_DIAGNOSTICS firmware route. */
(function (root) {
  'use strict';
  root.MYLO_DIAGNOSTIC_BUILD = true;
  root.MYLO_DIAGNOSTIC_USE_FETCH_ADAPTER = true;
  var api = root.MyloMobileDiagnostic;
  var gateEl = document.getElementById('gate');
  var stepsEl = document.getElementById('steps');
  var baseUrl = root.location.pathname.replace(/debugging-mobile\/?$/, '');
  var adapter = new root.MyloMobileFetchAdapter.FetchAdapter({ fetch: root.fetch.bind(root), origin: root.location.origin, baseUrl: baseUrl });
  var gate = api.diagnosticGate(root);
  var runner = new api.Runner({ adapter: adapter, onUpdate: render });
  var labels = {passed:'пройдено',failed:'ошибка',manual_required:'требуется ручная проверка',skipped:'пропущено',cancelled:'остановлено',timed_out:'таймаут',blocked:'заблокировано',pending:'ожидает',running:'выполняется'};
  function escapeHtml(value) { return String(value).replace(/[&<>"']/g, function (ch) { return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[ch]; }); }
  function render() {
    document.getElementById('run-all').disabled = !gate || runner.active || runner.resource || Boolean(runner.manualWait);
    document.getElementById('stop').disabled = !(runner.active || runner.resource || runner.manualWait);
    stepsEl.replaceChildren();
    runner.steps.forEach(function (step) {
      var row = document.createElement('article'); row.className = 'step ' + step.status;
      row.innerHTML = '<div class="step-head"><strong>' + escapeHtml(step.title) + '</strong><span class="status">' + escapeHtml(labels[step.status]) + '</span></div><p>' + escapeHtml(step.description) + '</p><dl><dt>Что проверяется</dt><dd>' + escapeHtml(step.title) + '</dd><dt>Ожидаемый результат</dt><dd>' + escapeHtml(step.expected) + '</dd><dt>Фактический результат</dt><dd>' + escapeHtml(step.actual || '—') + '</dd><dt>Время</dt><dd>' + escapeHtml(step.duration_ms == null ? '—' : step.duration_ms + ' ms') + '</dd><dt>Ошибка</dt><dd>' + escapeHtml(step.error_message || step.error_code || '—') + '</dd><dt>Ручное наблюдение</dt><dd>' + escapeHtml(step.manual_instruction || '—') + '</dd></dl>';
      if (step.status === 'manual_required') {
        var confirm = document.createElement('button'); confirm.textContent = 'Подтвердить шаг'; confirm.disabled = runner.active || runner.resource; confirm.onclick = function () { runner.confirmManual(step.id).then(render); };
        var skip = document.createElement('button'); skip.textContent = 'Пропустить'; skip.disabled = runner.active || runner.resource; skip.onclick = function () { runner.skipManual(step.id).then(render); }; row.append(confirm, skip);
      } else if (!runner.active && !runner.resource && step.category !== 'manual' && step.status === 'pending') {
        var run = document.createElement('button'); run.textContent = 'Запустить шаг'; run.onclick = function () { runner.run(step.id).then(render); }; row.append(run);
      }
      stepsEl.append(row);
    });
  }
  function download(name, text, type) { var anchor = document.createElement('a'); var url = URL.createObjectURL(new Blob([text], {type:type})); anchor.href = url; anchor.download = name; anchor.hidden = true; document.body.appendChild(anchor); anchor.click(); anchor.remove(); root.setTimeout(function () { URL.revokeObjectURL(url); }, 1000); }
  gateEl.textContent = gate ? 'Diagnostic/development gate включён. Только безопасные read-only проверки.' : 'Диагностический режим выключен. Страница недоступна.';
  gateEl.className = gate ? 'notice ok' : 'notice bad'; document.querySelector('.controls').hidden = !gate; document.querySelector('.connection').hidden = !gate; stepsEl.hidden = !gate;
  document.getElementById('run-all').onclick = function () { if (gate) runner.run().then(render); };
  document.getElementById('stop').onclick = function () { runner.stop(); render(); };
  document.getElementById('json').onclick = function () { download('mylo-mobile-diagnostic.json', runner.exportJson(), 'application/json;charset=utf-8'); };
  document.getElementById('txt').onclick = function () { download('mylo-mobile-diagnostic.txt', runner.exportText(), 'text/plain;charset=utf-8'); };
  root.addEventListener('online', function () { document.getElementById('connection').textContent = 'Соединение: online'; });
  root.addEventListener('offline', function () { document.getElementById('connection').textContent = 'Соединение: offline · reconnect bounded'; });
  render();
})(typeof globalThis === 'undefined' ? this : globalThis);
