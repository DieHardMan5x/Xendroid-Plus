// Telas novas do simulador: o hub Multiplayer, o backup do jogo, os patches com o jogo aberto, a
// falha ao abrir e o editor de toque respondem ao toque como no app.
import test from 'node:test';
import assert from 'node:assert/strict';
import { useSite } from './_site.mjs';

const site = useSite();
const ready = page => page.waitForFunction(() => typeof ready !== 'undefined' && ready === true && document.querySelector('#app').children.length > 0);
const open = async hash => { const page = await site.open(`pt-br/simulador/#${hash}`); await ready(page); return page; };
const click = (page, sel) => page.locator(`#app ${sel}`).first().click();
const text = page => page.locator('#app').innerText();

test('Multiplayer: três abas, uma ação primária no System Link e os códigos à mão recolhidos', async () => {
  const page = await open('multiplayer');
  try {
    assert.equal(await page.locator('#app .secnav [data-act="sec"]').count(), 3);
    await click(page, '[data-k="bs-link"]');
    assert.equal(await page.locator('#app .secbody .btn.primary', { hasText: 'Criar sala' }).count(), 1);
    assert.equal(await page.locator('#app [data-k="mp-offer"]').count(), 0, 'recolhido');
    await click(page, '[data-k="mpf-manual"]');
    assert.equal(await page.locator('#app [data-k="mp-offer"]').count(), 1);
    await click(page, '[data-k="mp-connect"]');
    assert.match(await text(page), /Informe um token XDP2O:/, 'campo vazio é recusado');
    await click(page, '[data-k="mp-paste"]');
    await click(page, '[data-k="mp-connect"]');
    assert.doesNotMatch(await text(page), /Informe um token XDP2O:/);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('a biblioteca tem sete ordenações, filtro Online e a contagem de salas na capa', async () => {
  const page = await open('library');
  try {
    assert.equal(await page.locator('#app [data-k="b-sort"] option').count(), 7);
    assert.ok(await page.locator('#app .b-grid .cv-live').count() >= 2);
    const all = await page.locator('#app .b-grid .b-card').count();
    await click(page, '[data-k="bf-online"]');
    const online = await page.locator('#app .b-grid .b-card').count();
    assert.ok(online > 0 && online < all);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('patches com o jogo aberto: com o Xbox Live ligado os ao vivo ficam bloqueados', async () => {
  const page = await open('ingame');
  try {
    await click(page, '[data-k="igq-patches"]');
    assert.equal(await page.locator('#app .sheet .warnline').count(), 0);
    await click(page, '[data-k="igp-close"]');
    await page.locator('#ch-vars select[data-var="1"]').selectOption('live');
    await click(page, '[data-k="igq-patches"]');
    assert.match(await text(page), /cheats que gravam na memória ficam bloqueados/);
    await click(page, '[data-k="igp-off"]');
    const live = await page.evaluate(() => { const g = curGame(); return g.patches.filter(igLive).filter(e => PON[g.id].has(e.id)).length; });
    assert.equal(live, 0);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('falha ao abrir: no máximo duas causas, a primeira correção é a primária, e o log fica escondido', async () => {
  const page = await open('launchfail');
  try {
    assert.equal(await page.locator('#app [data-act="lf-fix"]').count(), 2);
    assert.equal(await page.locator('#app .fail .btn.primary').count(), 1);
    assert.equal(await page.locator('#app .fail pre').count(), 0);
    await click(page, '[data-k="lf-log"]');
    assert.equal(await page.locator('#app .fail pre').count(), 1);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('backup do jogo: restaurar mostra a prévia e libera o desfazer', async () => {
  const page = await open('library');
  try {
    await page.evaluate(() => { S.sec.game = 'data'; go('game'); });
    assert.equal(await page.locator('#app [data-k="gb-undo"]').count(), 0);
    await click(page, '[data-k="gb-restore"]');
    await click(page, '[data-k="gb-apply"]');
    await click(page, '[data-k="m-ok"]');
    await click(page, '[data-k="gb-undo"]');
    assert.equal(await page.locator('#app [data-k="gb-undo"]').count(), 0);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('editor de toque: opacidade do controle entre 15% e 100%, e a grade passa por Livre', async () => {
  const page = await open('touchedit');
  try {
    await page.evaluate(() => { TE.sel = 'start'; render(); });
    for (let i = 0; i < 25; i++) await click(page, '[data-k="te-op-"]');
    assert.equal(await page.evaluate(() => teList().find(x => x.id === 'start').op), 0.15);
    for (let i = 0; i < 25; i++) await click(page, '[data-k="te-op+"]');
    assert.equal(await page.evaluate(() => teList().find(x => x.id === 'start').op), 1);
    await click(page, '[data-k="te-opg"]');
    assert.equal(await page.evaluate(() => teList().find(x => x.id === 'start').op), null);
    const seen = [];
    for (let i = 0; i < 4; i++) { await click(page, '[data-k="te-snap"]'); seen.push(await page.evaluate(() => TE.grid)); }
    assert.deepEqual(seen, ['wide', 'free', 'fine', 'standard']);
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});

test('teste de controles: circularidade só aparece com 90% dos setores', async () => {
  const page = await open('padtest');
  try {
    const r = await page.evaluate(() => {
      const p = { id: 'x' }, at = i => ptRound(p, 'l', Math.cos((i + .5) * Math.PI / 18), Math.sin((i + .5) * Math.PI / 18));
      let few; for (let i = 0; i < 32; i++) few = at(i);
      return [few, at(32), ptRound(p, 'l', .1, .1)];
    });
    assert.match(r[0].text, /Gire o analógico: 89%/);
    assert.deepEqual(r[1], { text: 'Circularidade 0,0%', tone: 'ok' });
    assert.deepEqual(r[2], r[1], 'ruído no centro não conta');
    assert.deepEqual(page.problems, []);
  } finally { await page.done(); }
});
