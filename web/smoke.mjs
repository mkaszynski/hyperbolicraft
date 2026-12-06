import assert from 'node:assert/strict';
import { createReadStream } from 'node:fs';
import { mkdir, realpath, stat } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, resolve, sep } from 'node:path';

const require = createRequire(import.meta.url);
const { chromium } = require(process.env.HC_PLAYWRIGHT_PATH || 'playwright-core');
const [site = 'build-wasm/site', output = 'screenshots/web', expectedCommit] = process.argv.slice(2);
for (const variable of ['DISPLAY', 'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'XAUTHORITY',
    'NIXOS_OZONE_WL', 'HYPRLAND_INSTANCE_SIGNATURE', 'LD_LIBRARY_PATH']) {
  delete process.env[variable];
}

const mime = {
  '.html': 'text/html', '.mjs': 'text/javascript', '.js': 'text/javascript',
  '.json': 'application/json', '.wasm': 'application/wasm', '.png': 'image/png',
};

async function serve(directory) {
  const root = await realpath(directory);
  const server = createServer(async (request, response) => {
    try {
      const { pathname } = new URL(request.url, 'http://localhost');
      const path = resolve(root, '.' + (pathname === '/' ? '/index.html' : decodeURIComponent(pathname)));
      if (!path.startsWith(root + sep) || !(await stat(path)).isFile()) {
        response.writeHead(404).end();
        return;
      }
      response.writeHead(200, { 'Content-Type': mime[extname(path)] || 'application/octet-stream' });
      createReadStream(path).pipe(response);
    } catch {
      response.writeHead(404).end();
    }
  });
  await new Promise((done) => server.listen(0, '127.0.0.1', done));
  return server;
}

const local = /^https?:\/\//.test(site) ? null : await serve(site);
const url = new URL(local ? `http://127.0.0.1:${local.address().port}/` : site);
url.searchParams.set('test', '1');
await mkdir(output, { recursive: true });
let browser;

function state(page) {
  return page.evaluate(() => window.hyperbolicraftState);
}

function ready(page, condition, argument) {
  return page.waitForFunction(condition, argument, { timeout: 25000 });
}

function moved(page, before) {
  return ready(page, (initial) => {
    const now = window.hyperbolicraftState;
    return now.tile !== initial.tile || Math.hypot(now.x - initial.x, now.z - initial.z) > 0.06;
  }, before);
}

function mobileLayout(width, height) {
  const scale = Math.min(1.2, Math.max(0.85, height / 540));
  const edge = 14 * scale;
  const radius = 58 * scale;
  const button = 54 * scale;
  const gap = 8 * scale;
  const clearance = width < 760 * scale || height > width ? 86 * scale : 0;
  const joystickY = height - edge - radius - clearance;
  const top = 42 * scale;
  const actionX = width - edge - button * 2 - gap;
  const sprintY = Math.max(top + button + gap, joystickY - radius - button - gap);
  const actionY = Math.max(top + button + gap, sprintY - button - gap);
  return {
    move: { x: edge + radius, y: joystickY },
    look: { x: width - edge - radius, y: joystickY },
    inventory: { x: actionX + button / 2, y: top + button / 2 },
    menu: { x: width - edge - button / 2, y: top + button / 2 },
    mine: { x: actionX + button / 2, y: actionY + button / 2 },
    place: { x: width - edge - button / 2, y: actionY + button / 2 },
    jump: { x: actionX + button / 2, y: actionY + 1.5 * button + gap },
    sneak: { x: width - edge - button / 2, y: actionY + 1.5 * button + gap },
    radius,
  };
}

function inventoryLayout(width, height) {
  const scale = Math.min(1, width / 540, height / 464);
  const panelX = Math.trunc((Math.trunc(width / scale) - 505) / 2);
  const panelY = Math.trunc((Math.trunc(height / scale) - 446) / 2);
  const point = (x, y) => ({ x: (panelX + x) * scale, y: (panelY + y) * scale });
  const barStart = Math.trunc((Math.trunc(width / scale) - 447) / 2);
  return {
    firstSlot: point(56, 391), craftingCell: point(54, 73), output: point(253, 96),
    hotbar: (index) => ({ x: (barStart + 50 * index + 23) * scale, y: height - 40 * scale }),
  };
}

async function start(page, touch) {
  const errors = [];
  const resources = new Set();
  page.on('pageerror', (error) => errors.push(error.message));
  page.on('response', (response) => {
    const path = new URL(response.url()).pathname;
    if (/hyperbolicraft\.(js|wasm|data)$/.test(path) && response.ok()) resources.add(path);
    if (response.status() >= 400 && !path.endsWith('favicon.ico')) errors.push(`${response.status()} ${path}`);
  });
  await page.goto(url.href, { waitUntil: 'domcontentloaded' });
  await ready(page, () => Boolean(document.documentElement.dataset.build && window.hyperbolicraftState?.columns));
  const commit = await page.locator('html').getAttribute('data-build');
  if (expectedCommit) assert.equal(commit, expectedCommit);
  for (const suffix of ['js', 'wasm', 'data']) {
    assert.ok([...resources].some((path) => path.endsWith(`/releases/${commit}/hyperbolicraft.${suffix}`)),
      `Loaded the matching ${suffix} asset`);
  }
  if (touch) {
    const play = await page.getByRole('button', { name: 'Play', exact: true }).boundingBox();
    await page.touchscreen.tap(play.x + play.width / 2, play.y + play.height / 2);
  } else {
    await page.getByRole('button', { name: 'Play', exact: true }).click();
  }
  await ready(page, (expectedTouch) => !window.hyperbolicraftState.paused &&
    window.hyperbolicraftState.touch === expectedTouch, touch);
  return errors;
}

async function desktopCheck() {
  const page = await browser.newPage({ viewport: { width: 960, height: 540 } });
  try {
    const errors = await start(page, false);
    await ready(page, () => document.pointerLockElement?.id === 'canvas');
    const initial = await state(page);
    await page.keyboard.down('KeyD');
    await moved(page, initial);
    await page.keyboard.up('KeyD');
    await page.keyboard.down('Shift');
    await ready(page, () => window.hyperbolicraftState.sneaking);
    await page.keyboard.up('Shift');
    await ready(page, () => !window.hyperbolicraftState.sneaking);
    const onGround = await state(page);
    await page.keyboard.press('Space');
    await ready(page, (height) => window.hyperbolicraftState.height > height + 0.1, onGround.height);
    await page.keyboard.press('2');
    await ready(page, () => window.hyperbolicraftState.selected === 1);
    await page.keyboard.press('KeyE');
    await ready(page, () => window.hyperbolicraftState.inventory);
    await page.screenshot({ path: `${output}/desktop-inventory.png` });
    await page.keyboard.press('KeyE');
    await ready(page, () => !window.hyperbolicraftState.inventory);
    await page.locator('#canvas').click({ position: { x: 480, y: 270 } });
    await ready(page, () => document.pointerLockElement?.id === 'canvas');
    await page.evaluate(() => document.exitPointerLock());
    await ready(page, () => window.hyperbolicraftState.paused);
    await page.locator('#canvas').click({ position: { x: 480, y: 270 } });
    await ready(page, () => !window.hyperbolicraftState.paused);
    await page.screenshot({ path: `${output}/desktop.png` });
    assert.deepEqual(errors, []);
  } catch (error) {
    await page.screenshot({ path: `${output}/desktop-failure.png` });
    console.error(await page.locator('#status').textContent(), await state(page));
    throw error;
  } finally {
    await page.close();
  }
}

async function touchCheck() {
  const page = await browser.newPage({
    viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true,
  });
  try {
    const errors = await start(page, true);
    const size = await page.locator('#canvas').boundingBox();
    const points = mobileLayout(size.width, size.height);
    const slots = inventoryLayout(size.width, size.height);
    const input = await page.context().newCDPSession(page);
    const tap = (point) => page.touchscreen.tap(point.x, point.y);
    const gesture = async (type, touchPoints) => input.send('Input.dispatchTouchEvent', { type, touchPoints });
    await gesture('touchStart', [{ ...points.mine, id: 1 }]);
    await ready(page, () => window.hyperbolicraftState.edits > 0 && window.hyperbolicraftState.held > 0);
    await gesture('touchEnd', []);
    await tap(points.inventory);
    await ready(page, () => window.hyperbolicraftState.inventory);
    await gesture('touchStart', [{ ...slots.firstSlot, id: 1 }]);
    await gesture('touchMove', [{ ...slots.craftingCell, id: 1 }]);
    await gesture('touchEnd', []);
    await ready(page, () => window.hyperbolicraftState.output === 4);
    await tap(slots.output);
    await ready(page, () => window.hyperbolicraftState.cursor === 4);
    await tap(slots.firstSlot);
    await ready(page, () => window.hyperbolicraftState.held === 4 && window.hyperbolicraftState.cursor === 0);
    // Queue all four input events together so automation overhead can't widen the gesture.
    await Promise.all([
      gesture('touchStart', [{ ...slots.firstSlot, id: 4 }]), gesture('touchEnd', []),
      gesture('touchStart', [{ ...slots.firstSlot, id: 5 }]), gesture('touchEnd', []),
    ]);
    await ready(page, () => window.hyperbolicraftState.held === 2 && window.hyperbolicraftState.cursor === 2);
    await page.screenshot({ path: `${output}/touch-inventory.png` });
    await tap(points.inventory);
    await ready(page, () => !window.hyperbolicraftState.inventory && window.hyperbolicraftState.held === 4);
    await tap(slots.hotbar(1));
    await ready(page, () => window.hyperbolicraftState.selected === 1);
    await tap(slots.hotbar(0));
    await ready(page, () => window.hyperbolicraftState.selected === 0);

    const left = { ...points.move, id: 1 };
    const right = { ...points.look, id: 2 };
    const initial = await state(page);
    await gesture('touchStart', [left, right]);
    await gesture('touchMove', [
      { ...left, y: left.y - points.radius },
      { ...right, y: right.y + points.radius / 2 },
    ]);
    await moved(page, initial);
    await ready(page, (pitch) => window.hyperbolicraftState.pitch < pitch - 0.04, initial.pitch);
    await gesture('touchEnd', []);
    await gesture('touchStart', [right]);
    await gesture('touchMove', [{ ...right, y: right.y + points.radius / 3 }]);
    await ready(page, () => window.hyperbolicraftState.pitch < -0.65);
    await gesture('touchEnd', []);
    const beforePlace = await state(page);
    await tap(points.place);
    await ready(page, (before) => window.hyperbolicraftState.edits > before.edits &&
      window.hyperbolicraftState.held < before.held, beforePlace);
    await gesture('touchStart', [{ ...points.sneak, id: 3 }]);
    await ready(page, () => window.hyperbolicraftState.sneaking);
    await gesture('touchEnd', []);
    await ready(page, () => !window.hyperbolicraftState.sneaking);
    await tap(points.menu);
    await ready(page, () => window.hyperbolicraftState.paused);
    await tap(points.menu);
    await ready(page, () => !window.hyperbolicraftState.paused);
    await page.screenshot({ path: `${output}/touch.png` });

    await page.keyboard.press('KeyE');
    await ready(page, () => window.hyperbolicraftState.inventory && !window.hyperbolicraftState.touch);
    await tap(points.inventory);
    await ready(page, () => !window.hyperbolicraftState.inventory && window.hyperbolicraftState.touch);
    await page.setViewportSize({ width: 844, height: 390 });
    await ready(page, () => document.getElementById('canvas').clientWidth === 844);
    const landscape = mobileLayout(844, 390);
    await tap(landscape.inventory);
    await ready(page, () => window.hyperbolicraftState.inventory);
    await page.screenshot({ path: `${output}/touch-landscape-inventory.png` });

    await page.reload({ waitUntil: 'domcontentloaded' });
    await ready(page, () => document.documentElement.dataset.build && window.hyperbolicraftState?.columns);
    assert.equal((await state(page)).edits, 0, 'A reload starts a fresh unsaved world');
    assert.deepEqual(errors, []);
  } catch (error) {
    await page.screenshot({ path: `${output}/touch-failure.png` });
    console.error(await page.locator('#status').textContent(), await state(page));
    throw error;
  } finally {
    await page.close();
  }
}

try {
  const args = ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--disable-dev-shm-usage'];
  browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME, args });
  await desktopCheck();
  await touchCheck();
  console.log('Keyboard, mouse, and real browser touch events passed.');
} finally {
  await browser?.close();
  local?.close();
}
