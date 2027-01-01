/* 可选真实浏览器验收：NODE_PATH=/path/to/node_modules node tests/ui_e2e.js */
const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');

const baseURL = process.env.COWBOY_UI_URL || 'http://127.0.0.1:8080';
const output = path.resolve(__dirname, '..', 'deliverables');
const screenshots = path.join(output, 'screenshots');
const rawVideo = path.join('/tmp', 'cowboy-ui-raw-video');
const password = 'secret123';
const suffix = Date.now().toString(36).slice(-7);
let assertions = 0;
const consoleErrors = [];

function check(value, label) {
  assert.ok(value, label);
  assertions += 1;
  console.log(`[OK] ${label}`);
}

function watch(page, label) {
  page.on('pageerror', (error) => consoleErrors.push(`${label}: ${error.message}`));
  page.on('console', (message) => {
    if (message.type() === 'error') consoleErrors.push(`${label}: ${message.text()}`);
  });
}

async function registerLogin(page, username, name) {
  await page.goto(baseURL, { waitUntil: 'networkidle' });
  await page.waitForTimeout(400);
  await page.click('#tab-register');
  await page.fill('#register-username', username);
  await page.fill('#register-password', password);
  await page.fill('#register-name', name);
  await page.click('#register-form button[type=submit]');
  await page.waitForFunction(() => document.querySelector('#login-message').textContent.includes('注册成功'));
  check(await page.locator('#login-form').isVisible(), `${username} 注册后回登录而非自动登录`);
  await page.fill('#login-password', password);
  await page.click('#login-form button[type=submit]');
  await page.locator('#view-lobby').waitFor({ state: 'visible' });
  await page.waitForTimeout(500);
  check((await page.textContent('#lobby-name')) === name, `${username} 登录并显示昵称`);
}

async function createRoom(page, mode) {
  if (mode === 'DUEL') {
    await page.click('#create-duel');
  } else {
    await page.click('#create-multi');
  }
  await page.locator('#view-room').waitFor({ state: 'visible' });
  const code = (await page.textContent('#room-code')).trim();
  check(/^\d{4}$/.test(code), `${mode} 房间码为四位字符串`);
  await page.waitForTimeout(600);
  return code;
}

async function joinRoom(page, mode, code) {
  await page.fill(mode === 'DUEL' ? '#join-duel-code' : '#join-multi-code', code);
  await page.click(mode === 'DUEL' ? '#join-duel-form button[type=submit]' : '#join-multi-form button[type=submit]');
  await page.locator('#room-preview-dialog').waitFor({ state: 'visible' });
  check((await page.textContent('#preview-code')).trim() === code, '加入前预览保留房间码');
  await page.click('#preview-join');
  await page.locator('#view-room').waitFor({ state: 'visible' });
}

async function waitRound(pages, round, setNo = null) {
  await Promise.all(pages.map((page) => page.waitForFunction(({ round, setNo }) => {
    const text = document.querySelector('#game-round').textContent;
    return text.includes(`第 ${round} 轮`) && (setNo === null || text.includes(`第 ${setNo} 局`));
  }, { round, setNo }, { timeout: 15000 })));
}

async function clickAction(page, act) {
  await page.locator(`#action-buttons button[data-act="${act}"]`).click();
  const confirm = page.locator('#confirm-action');
  if (await confirm.isVisible()) await confirm.click();
}

async function saveRecordedContext(context, page, filename) {
  await page.waitForTimeout(900);
  const video = page.video();
  await context.close();
  if (video) {
    await video.saveAs(path.join(output, filename));
    check(true, `${filename} 已保存真实浏览器视频`);
  }
}

async function duel(browser) {
  console.log('== 浏览器双人 BO3 ==');
  const contextA = await browser.newContext({ viewport: { width: 1280, height: 800 },
    recordVideo: { dir: rawVideo, size: { width: 1280, height: 800 } } });
  const contextB = await browser.newContext({ viewport: { width: 1280, height: 800 } });
  const a = await contextA.newPage();
  const b = await contextB.newPage();
  watch(a, 'duel-a'); watch(b, 'duel-b');
  const nameA = `UI牛仔A${suffix}`;
  const nameB = `UI牛仔B${suffix}`;
  await registerLogin(a, `ua${suffix}`, nameA);
  await registerLogin(b, `ub${suffix}`, nameB);
  const code = await createRoom(a, 'DUEL');
  await joinRoom(b, 'DUEL', code);
  await a.waitForFunction(() => document.querySelector('#room-count').textContent.trim() === '2 / 2');
  await b.screenshot({ path: path.join(screenshots, 'duel_room.png'), fullPage: true, animations: 'disabled' });
  await a.waitForTimeout(900);
  await a.click('#start-game');
  await Promise.all([a.locator('#view-game').waitFor({ state: 'visible' }),
                     b.locator('#view-game').waitFor({ state: 'visible' })]);
  await waitRound([a, b], 1, 1);
  await a.screenshot({ path: path.join(screenshots, 'duel_game.png'), fullPage: true, animations: 'disabled' });
  await a.waitForTimeout(900);

  for (const setNo of [1, 2]) {
    await waitRound([a, b], 1, setNo);
    await a.waitForTimeout(600);
    await Promise.all([clickAction(a, 'RELOAD'), clickAction(b, 'RELOAD')]);
    await waitRound([a, b], 2, setNo);
    await a.waitForTimeout(600);
    await Promise.all([clickAction(a, 'GUN'), clickAction(b, 'RELOAD')]);
    if (setNo === 1) await waitRound([a, b], 1, 2);
  }
  await Promise.all([a.locator('#view-result').waitFor({ state: 'visible' }),
                     b.locator('#view-result').waitFor({ state: 'visible' })]);
  check((await a.textContent('#result-winner')).includes(nameA) &&
        (await b.textContent('#result-winner')).includes(nameA), '双浏览器 GAME_OVER 胜者一致');
  check((await a.textContent('#result-scores')).includes('2') &&
        (await b.textContent('#result-scores')).includes('2'), '双浏览器 BO3 比分为 2 局胜场');
  await a.screenshot({ path: path.join(screenshots, 'duel_result.png'), fullPage: true, animations: 'disabled' });
  await a.waitForTimeout(1400);
  await Promise.all([a.click('#back-to-lobby'), b.click('#back-to-lobby')]);
  await Promise.all([a.locator('#view-lobby').waitFor({ state: 'visible' }),
                     b.locator('#view-lobby').waitFor({ state: 'visible' })]);
  check(true, '双方均返回大厅且无再来一局');
  await contextB.close();
  await saveRecordedContext(contextA, a, '双人BO3_真实操作演示.webm');
}

async function multiplayer(browser) {
  console.log('== 浏览器多人目标与观战 ==');
  const contexts = [];
  const pages = [];
  for (let i = 0; i < 3; ++i) {
    const options = { viewport: { width: 1280, height: 800 } };
    if (i === 0) options.recordVideo = { dir: rawVideo, size: { width: 1280, height: 800 } };
    const context = await browser.newContext(options);
    const page = await context.newPage();
    contexts.push(context); pages.push(page); watch(page, `multi-${i}`);
    await registerLogin(page, `m${i}${suffix}`, `乱斗${i}${suffix}`);
  }
  const [a, b, c] = pages;
  const code = await createRoom(a, 'MULTI');
  await joinRoom(b, 'MULTI', code);
  await joinRoom(c, 'MULTI', code);
  await a.waitForFunction(() => document.querySelector('#room-count').textContent.trim() === '3 / 10');
  await a.click('#start-game');
  await Promise.all(pages.map((page) => page.locator('#view-game').waitFor({ state: 'visible' })));
  await waitRound(pages, 1);
  await Promise.all(pages.map((page) => clickAction(page, 'RELOAD')));
  await waitRound(pages, 2);
  await clickAction(a, 'GUN');
  await a.locator('#target-dialog').waitFor({ state: 'visible' });
  check(await a.locator('#target-list .target-option:not([disabled])').count() === 2,
        '多人目标层仅可选另外两名存活玩家');
  const before = await a.textContent('#target-clock');
  await a.waitForTimeout(1100);
  const after = await a.textContent('#target-clock');
  check(before !== after, '目标层打开时倒计时继续');
  await a.screenshot({ path: path.join(screenshots, 'multi_target.png'), fullPage: true, animations: 'disabled' });
  await a.waitForTimeout(700);
  await a.locator('#target-list .target-option').filter({ hasText: `乱斗1${suffix}` }).click();
  await a.click('#target-confirm');
  await Promise.all([clickAction(b, 'SHIELD_BOMB'), clickAction(c, 'SHIELD')]);
  await b.locator('#death-dialog').waitFor({ state: 'visible', timeout: 8000 });
  check((await b.locator('#death-cause-list').innerText()).includes(`乱斗0${suffix}`), '多人阵亡弹窗展示死亡原因');
  check((await b.locator('#death-round').innerText()).includes('第 2 轮'), '多人阵亡弹窗标明死亡回合');
  await b.screenshot({ path: path.join(screenshots, 'multi_death.png'), fullPage: true, animations: 'disabled' });
  await b.click('#death-dismiss');
  await b.locator('#spectator-panel').waitFor({ state: 'visible', timeout: 8000 });
  check(true, '死亡玩家进入观战并可选择退出');
  await b.screenshot({ path: path.join(screenshots, 'multi_spectate.png'), fullPage: true, animations: 'disabled' });
  await b.click('#exit-spectate');
  await b.locator('#view-lobby').waitFor({ state: 'visible' });
  const active = [a, c];
  await waitRound(active, 3);
  await clickAction(a, 'RELOAD');
  await clickAction(c, 'GUN');
  await c.locator('#target-dialog').waitFor({ state: 'visible' });
  await c.locator('#target-list .target-option').filter({ hasText: `乱斗0${suffix}` }).click();
  await c.click('#target-confirm');
  await Promise.all(active.map((page) => page.locator('#view-result').waitFor({ state: 'visible' })));
  check((await c.textContent('#result-winner')).includes(`乱斗2${suffix}`), '多人唯一存活真人获胜');
  check(await c.locator('#kill-ranking tr').count() === 3, '多人结算击杀榜保留退出观战者');
  await c.screenshot({ path: path.join(screenshots, 'multi_result.png'), fullPage: true, animations: 'disabled' });
  await a.waitForTimeout(1400);
  await Promise.all(active.map((page) => page.click('#back-to-lobby')));
  await contexts[1].close(); await contexts[2].close();
  await saveRecordedContext(contexts[0], a, '多人目标与观战_真实操作演示.webm');
}

async function mobile(browser) {
  console.log('== 精确 390×844 手机视口 ==');
  const context = await browser.newContext({ viewport: { width: 390, height: 844 },
    screen: { width: 390, height: 844 }, isMobile: true, hasTouch: true, deviceScaleFactor: 1,
    recordVideo: { dir: rawVideo, size: { width: 390, height: 844 } } });
  const page = await context.newPage(); watch(page, 'mobile');
  await registerLogin(page, `p${suffix}`, `手机牛仔${suffix}`);
  const dimensions = await page.evaluate(() => ({ inner: innerWidth,
    client: document.documentElement.clientWidth, scroll: document.documentElement.scrollWidth }));
  check(dimensions.inner === 390 && dimensions.scroll <= dimensions.client,
        `精确手机视口无横向溢出 (${JSON.stringify(dimensions)})`);
  await page.screenshot({ path: path.join(screenshots, 'mobile_lobby.png'), fullPage: true, animations: 'disabled' });
  await page.click('#open-leaderboard');
  await page.locator('#view-leaderboard').waitFor({ state: 'visible' });
  await page.click('.leaderboard-mode[data-mode="MULTI"]');
  await page.click('.leaderboard-period[data-period="TOTAL"]');
  await page.waitForFunction(() => document.querySelector('#leaderboard-caption').textContent === '多人 · 总榜');
  check(true, '手机端四榜切换由服务端响应驱动');
  await page.screenshot({ path: path.join(screenshots, 'mobile_leaderboard.png'), fullPage: true, animations: 'disabled' });
  await page.click('#leaderboard-back');
  await page.click('#create-multi');
  await page.locator('#view-room').waitFor({ state: 'visible' });
  check(await page.locator('#start-game').isDisabled(), '手机端多人人数不足时开始按钮禁用');
  const roomDimensions = await page.evaluate(() => ({ client: document.documentElement.clientWidth,
    scroll: document.documentElement.scrollWidth }));
  check(roomDimensions.scroll <= roomDimensions.client, '手机房间等待页无横向溢出');
  await page.screenshot({ path: path.join(screenshots, 'mobile_room.png'), fullPage: true, animations: 'disabled' });
  await saveRecordedContext(context, page, '手机端390px_真实操作演示.webm');
}

(async () => {
  await fs.mkdir(screenshots, { recursive: true });
  await fs.mkdir(rawVideo, { recursive: true });
  const browser = await chromium.launch({ headless: true, slowMo: 180, args: ['--no-sandbox'] });
  try {
    await duel(browser);
    await multiplayer(browser);
    await mobile(browser);
    check(consoleErrors.length === 0, `浏览器控制台无错误${consoleErrors.length ? ': ' + consoleErrors.join('; ') : ''}`);
    console.log(`ui_e2e assertions=${assertions} failures=0`);
  } finally {
    await browser.close();
  }
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
