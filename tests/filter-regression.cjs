'use strict';

// Additional M05.1 coverage. Existing build/opencode/m05/filter-slots.cjs is
// deliberately left untouched; this harness follows the current public UI.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {spawn} = require('node:child_process');
const {once} = require('node:events');
const {chromium} = require('../../../../web-deps/node_modules/playwright-core');

const root = path.resolve(__dirname, '..');
const app = path.join(root, 'desktop', 'app.py');
const {starter} = require(path.join(root, 'web', 'app.js'));
const data = fs.mkdtempSync(path.join(os.tmpdir(), 'mylo-filter-regression-'));
const valid = name => ({version: 1, name, base: 1, p: [1, 2, 3, 4], hidden: false, factory: false});

async function run() {
  const browser = await chromium.launch({channel: 'msedge', headless: true});
  const page = await browser.newPage({viewport: {width: 1380, height: 950}});
  const child = spawn('python', [app, '--demo', '--no-browser', '--idle', '60', '--data', data],
    {cwd: root, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe']});
  let stderr = '';
  child.stderr.on('data', chunk => { stderr += chunk.toString(); });
  try {
    const [chunk] = await once(child.stdout, 'data');
    await page.goto(chunk.toString().trim());
    await page.locator('#desktopNav [data-page=library]').click();
    const slots = page.locator('#cameraRecipes .recipe-slot');
    await slots.first().waitFor();
    assert.equal(await slots.count(), 4, 'all four slots are rendered');

    // Empty initial bank.
    assert.deepEqual(await slots.locator('.recipe-slot-state').allTextContents(),
      ['Свободен', 'Свободен', 'Свободен', 'Свободен']);

    // Load four distinct user recipes and verify slot order.
    const selects = page.locator('#cameraRecipes select[aria-label^="Рецепт для слота"]');
    assert.equal(await selects.count(), 4);
    for (let i = 0; i < 4; i++) {
      await selects.nth(i).selectOption(String(6 + i));
      await page.getByRole('button', {name: 'Загрузить в камеру'}).nth(i).click();
      await page.getByText(/Виртуальная камера: фильтр сохранён в слоте/).waitFor();
    }
    assert.deepEqual(await slots.locator('.recipe-slot-state').allTextContents(),
      ['Дача 2003', 'Полароид', 'Сумерки', 'Золотой час']);

    // Reload persistence and order preservation.
    await page.reload();
    await page.locator('#desktopNav [data-page=library]').click();
    await slots.first().waitFor();
    assert.deepEqual(await slots.locator('.recipe-slot-state').allTextContents(),
      ['Дача 2003', 'Полароид', 'Сумерки', 'Золотой час']);

    // Replacement confirmation: cancel keeps the old recipe, accept replaces it.
    await selects.nth(0).selectOption('7');
    page.once('dialog', dialog => { assert.match(dialog.message(), /Заменить/); dialog.dismiss(); });
    await page.getByRole('button', {name: 'Загрузить в камеру'}).nth(0).click();
    await page.waitForTimeout(150);
    assert.equal(await slots.nth(0).locator('.recipe-slot-state').textContent(), 'Дача 2003');
    await selects.nth(0).selectOption('7');
    page.once('dialog', dialog => { assert.match(dialog.message(), /Заменить/); dialog.accept(); });
    await page.getByRole('button', {name: 'Загрузить в камеру'}).nth(0).click();
    await page.getByText(/Виртуальная камера: фильтр сохранён в слоте/).waitFor();
    assert.equal(await slots.nth(0).locator('.recipe-slot-state').textContent(), 'Полароид');

    // Release/clear returns the slot to the empty state after reload.
    page.once('dialog', dialog => { assert.match(dialog.message(), /Удалить/); dialog.accept(); });
    await slots.nth(3).getByRole('button', {name: 'Освободить'}).click();
    await page.getByText(/Виртуальная камера: слот 4 освобождён/).waitFor();
    assert.equal(await slots.nth(3).locator('.recipe-slot-state').textContent(), 'Свободен');
    await page.reload();
    await page.locator('#desktopNav [data-page=library]').click();
    await slots.first().waitFor();
    assert.equal(await slots.nth(3).locator('.recipe-slot-state').textContent(), 'Свободен');

    // Import validation: malformed JSON, duplicate names, and invalid bounds.
    const load = page.locator('#load');
    await load.setInputFiles({name: 'malformed.json', mimeType: 'application/json', buffer: Buffer.from('{')});
    await page.locator('#notice[role="alert"]').waitFor();
    const current = {version: 1, items: starter()};
    const duplicate = {...current, items: [...current.items, {...current.items[6]}]};
    await load.setInputFiles({name: 'duplicate.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(duplicate))});
    await page.locator('#notice[role="alert"]').waitFor();
    const invalid = {...current, items: current.items.map((item, i) => i === 6 ? {...item, p: [101, 0, 0, 0]} : item)};
    await load.setInputFiles({name: 'bounds.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(invalid))});
    await page.locator('#notice[role="alert"]').waitFor();

    // Round-trip export/import preserves the collection and slot-visible order.
    const [download] = await Promise.all([
      page.waitForEvent('download'), page.locator('#export').click()
    ]);
    const exported = await fs.promises.readFile(await download.path());
    page.once('dialog', dialog => dialog.accept());
    await load.setInputFiles({name: 'round-trip.json', mimeType: 'application/json', buffer: exported});
    await page.getByText('Набор сохранён').waitFor();
    assert.deepEqual(await page.locator('#list .row strong').evaluateAll(nodes =>
      nodes.map(node => node.firstChild?.textContent || '')),
      ['ЧИСТО', 'ТЁПЛАЯ ПАМЯТЬ', 'ЛЕТО 2007', 'ХОЛОДНЫЙ ДВОР', 'РОЗОВЫЙ ШУМ', 'Ч/Б ДЕЛА',
       'Дача 2003', 'Полароид', 'Сумерки', 'Золотой час', 'Плёнка 400', 'Вишня']);

    // Simulated persistence failure is surfaced and leaves the in-memory list usable.
    await page.evaluate(() => {
      const original = localStorage.setItem.bind(localStorage);
      localStorage.setItem = () => { throw new Error('synthetic persistence failure'); };
      window.__restoreStorage = () => { localStorage.setItem = original; };
    });
    await page.locator('#list .row').nth(6).locator('button').nth(1).click();
    await page.getByText(/Доступно только до закрытия страницы/).waitFor();
    assert.equal(await page.locator('#list .row').count(), 12);
    await page.evaluate(() => window.__restoreStorage());

    console.log('PASS four slots, empty, replacement confirmation, release, reload, duplicate, malformed, bounds, order, persistence failure, round-trip');
  } finally {
    if (child.exitCode === null) child.kill();
    await browser.close();
    if (stderr) fs.writeFileSync(path.join(__dirname, 'filter-regression.stderr.log'), stderr);
    fs.rmSync(data, {recursive: true, force: true});
  }
}

run().catch(error => { console.error(error); process.exitCode = 1; });
