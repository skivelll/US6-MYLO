(() => {
  const $ = (selector) => document.querySelector(selector);
  const list = $("#steps");
  const status = $("#run-status");
  const api = "/debugging-pc/api/";
  let snapshot = null;
  const labels = {
    passed: "Пройдено", failed: "Ошибка", manual_required: "Нужна ручная проверка",
    skipped: "Пропущено", cancelled: "Остановлено", timed_out: "Тайм-аут",
    blocked: "Заблокировано", pending: "Ожидает", running: "Выполняется"
  };
  async function post(name, body = {}) {
    const response = await fetch(api + name, {method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(body)});
    const value = await response.json();
    if (!response.ok) throw new Error(value.message || value.error || `HTTP ${response.status}`);
    return value;
  }
  function stepCard(step) {
    const card = document.createElement("article"); card.className = "step";
    const main = document.createElement("div");
    const title = document.createElement("h3"); title.textContent = step.title;
    const desc = document.createElement("p"); desc.textContent = step.description;
    const info = document.createElement("div"); info.className = "meta";
    info.textContent = `${step.id} · ${step.category}/${step.evidence} · ${step.duration_ms == null ? "—" : step.duration_ms + " мс"}`;
    const expected = document.createElement("p"); expected.textContent = `Ожидается: ${step.expected}`;
    main.append(title, desc, info, expected);
    if (step.actual) { const actual = document.createElement("p"); actual.textContent = `Фактически: ${step.actual}`; main.append(actual); }
    if (step.error_message) { const error = document.createElement("p"); error.textContent = `Сообщение: ${step.error_message}`; main.append(error); }
    if (step.manual_instruction) { const manual = document.createElement("p"); manual.textContent = step.manual_instruction; main.append(manual); }
    const controls = document.createElement("div"); controls.className = "step-controls";
    const badge = document.createElement("span"); badge.className = `badge ${step.status}`; badge.textContent = labels[step.status] || step.status; controls.append(badge);
    if (step.status === "pending" || ["failed","timed_out","cancelled"].includes(step.status)) controls.append(button("Запустить шаг", () => callStep(step.id)));
    if (["failed","timed_out","cancelled"].includes(step.status) && step.retryable && step.read_only && step.idempotent) controls.append(button("Повторить", () => command("retry", {step_id:step.id})));
    if (step.status === "manual_required") {
      controls.append(button("Подтвердить вручную", () => command("manual/confirm", {step_id:step.id})));
      controls.append(button("Пропустить", () => command("manual/skip", {step_id:step.id})));
    }
    card.append(main, controls); return card;
  }
  function button(text, handler) { const b=document.createElement("button"); b.textContent=text; b.addEventListener("click",handler); return b; }
  function render(report) {
    snapshot=report; list.replaceChildren(...report.steps.map(stepCard));
    const summary=report.summary; $("#summary").replaceChildren(...Object.entries(summary).map(([key,value])=>{const node=document.createElement("span");node.className="counter";node.textContent=`${labels[key]||key}: ${value}`;return node;}));
    const displayStatus=summary.failed||summary.timed_out ? "Ошибка" : summary.blocked ? "Завершено с ограничениями" : summary.manual_required ? "Нужна ручная проверка" : labels[report.status]||report.status;
    status.textContent=`${displayStatus} · запуск ${report.run_id}`;
    $("#stop").disabled=report.status!=="running";
  }
  async function refresh() { const response=await fetch(api+"status",{cache:"no-store"}); if(response.ok){const value=await response.json();render(value.report);$("#stop").disabled=!value.running;if(value.running)window.setTimeout(refresh,250);} }
  async function command(name,body={}) { try { const value=await post(name,body); if(value.report)render(value.report); else if(value.steps)render({steps:snapshot.steps.map(step=>step.id===value.id?value:step),summary:snapshot.summary,run_id:snapshot.run_id,status:snapshot.status,build:snapshot.build}); await refresh(); } catch(error){status.textContent=`Ошибка: ${error.message}`;} }
  async function callStep(step_id) { try { const value=await post("step",{step_id});if(value.report)render(value.report);await refresh(); } catch(error){status.textContent=`Ошибка: ${error.message}`;} }
  $("#run-all").addEventListener("click",()=>command("start"));
  $("#stop").addEventListener("click",()=>command("stop"));
  $("#export").addEventListener("click",async()=>{try{const files=await post("export",{});for(const name of [files.json,files.txt]){const a=document.createElement("a");a.href=api+"download/"+encodeURIComponent(name);a.download=name;a.click();}status.textContent="JSON и TXT подготовлены.";}catch(error){status.textContent=`Экспорт не выполнен: ${error.message}`;}});
  document.querySelectorAll("[data-authorize]").forEach(button=>button.addEventListener("click",async()=>{
    const step_id=button.dataset.authorize;
    const expected=snapshot?.steps.find(step=>step.id===step_id)?.expected||"";
    const dataset_id="diag-synthetic-readonly-1";
    const text=`Для тестовой копии будут созданы только synthetic data. Исходные fixture не изменяются.\n\nВведите точную строку подтверждения:\n${dataset_id}|${step_id}|${expected}`;
    const entered=window.prompt(text);
    if(entered!==`${dataset_id}|${step_id}|${expected}`){status.textContent="Подтверждение не совпало; действие не выполнено.";return;}
    try {const result=await post("authorize-synthetic",{step_id,dataset_id,action:step_id});status.textContent=`${step_id}: ${labels[result.status]||result.status}`;await refresh();}catch(error){status.textContent=`Действие заблокировано: ${error.message}`;}
  }));
  refresh().catch(()=>{status.textContent="Диагностический runner недоступен.";});
})();
