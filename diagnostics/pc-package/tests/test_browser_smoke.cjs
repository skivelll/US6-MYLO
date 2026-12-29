// Browser smoke recipe for manual in-app verification; no product routes are used.
// The executable browser evidence is recorded in REPORT.md with the exact harness URL.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const html = fs.readFileSync(path.join(__dirname, '..', 'static', 'debugging-pc.html'), 'utf8');
const js = fs.readFileSync(path.join(__dirname, '..', 'static', 'debugging-pc.js'), 'utf8');

assert.match(html, /MYLO PC Diagnostics · diag\.v1-host/);
assert.match(html, /Запустить безопасные проверки/);
assert.match(html, /Остановить/);
assert.match(html, /Скачать JSON и TXT/);
assert.match(html, /Подтвердить тестовое редактирование копии/);
assert.doesNotMatch(html, /href=["']\/debugging-pc["']/);
assert.match(js, /manual\/confirm/);
assert.match(js, /manual\/skip/);
assert.match(js, /authorize-synthetic/);
assert.match(js, /download\//);
assert.match(js, /read_only && step\.idempotent/);
console.log('PC browser static smoke: 10 assertions PASS');
