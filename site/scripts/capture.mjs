import {execFileSync} from 'node:child_process';
import {createServer} from 'node:http';
import {cp, mkdir, mkdtemp, readFile, rm, symlink, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, extname, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';

process.env.PLAYWRIGHT_BROWSERS_PATH ??= '0';
const {chromium} = await import('playwright');
const scripts = dirname(fileURLToPath(import.meta.url));
const site = dirname(scripts);
const app = resolve(site, '../app');
const scratch = await mkdtemp(join(tmpdir(), 'biopass-demo-'));
const output = join(site, 'public/captures');
const width = 1100;
const height = 760;
const shots = {};
let browser;
let server;

function runBun(args) {
  execFileSync('bun', args, {cwd: scratch, stdio: 'inherit'});
}

try {
  for (const file of ['src', 'index.html', 'package.json', 'bun.lock', 'tsconfig.json', 'tsconfig.node.json', 'vite.config.ts']) {
    await cp(join(app, file), join(scratch, file), {recursive: true});
  }
  try {
    await readFile(join(app, 'node_modules/vite/package.json'));
    await symlink(join(app, 'node_modules'), join(scratch, 'node_modules'), 'dir');
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
    runBun(['install', '--frozen-lockfile']);
  }
  runBun(['run', 'build']);

  const dist = join(scratch, 'dist');
  const manifest = await readFile(join(app, 'src-tauri/Cargo.toml'), 'utf8');
  const version = manifest.match(/^version\s*=\s*"([^"]+)"/m)?.[1] ?? '';
  const html = (await readFile(join(dist, 'index.html'), 'utf8')).replace(
    /<script type="module" crossorigin src="([^"]+)"><\/script>/,
    (_, entry) => `<script type="module">window.__demoVersion = ${JSON.stringify(version)}; await import('/__demo/fixture.mjs'); await import(${JSON.stringify(entry)});</script>`,
  );
  if (!html.includes('/__demo/fixture.mjs')) throw new Error('Could not locate the frontend entry script');
  const assets = new Map([
    ['/__demo/fixture.mjs', join(scripts, 'fixture.mjs')],
    ['/__demo/portrait.svg', join(scripts, 'portrait.svg')],
    ['/__demo/mocks.js', join(scratch, 'node_modules/@tauri-apps/api/mocks.js')],
  ]);
  const mime = {'.js': 'application/javascript', '.mjs': 'application/javascript', '.css': 'text/css', '.svg': 'image/svg+xml'};
  server = createServer(async (request, response) => {
    const {pathname} = new URL(request.url, 'http://127.0.0.1');
    try {
      const file = assets.get(pathname) ?? (pathname.startsWith('/assets/') ? join(dist, pathname) : null);
      response.setHeader('Content-Type', file ? mime[extname(file)] ?? 'application/octet-stream' : 'text/html');
      response.end(file ? await readFile(file) : html);
    } catch {
      response.writeHead(404).end();
    }
  });
  await new Promise((done, fail) => {
    server.once('error', fail);
    server.listen(0, '127.0.0.1', done);
  });

  browser = await chromium.launch();
  const page = await browser.newPage({viewport: {width, height}, deviceScaleFactor: 1, colorScheme: 'dark', reducedMotion: 'reduce'});
  const errors = [];
  page.on('pageerror', (error) => errors.push(error.message));
  page.on('console', (message) => {if (message.type() === 'error') errors.push(message.text());});
  const origin = `http://127.0.0.1:${server.address().port}`;
  await page.route('**/*', (route) => route.request().url().startsWith(origin) ? route.continue() : route.abort());
  await page.goto(origin);
  await page.addStyleTag({content: '*, *::before, *::after { transition: none !important; animation: none !important; }'});
  await page.getByRole('heading', {name: 'Biopass Configuration'}).waitFor();
  await mkdir(output, {recursive: true});

  async function position(locator, top = 136) {
    await locator.evaluate((element, y) => window.scrollBy(0, element.getBoundingClientRect().top - y), top);
  }

  async function shot(name, focus) {
    await page.evaluate(async () => {
      await document.fonts.ready;
      await Promise.all([...document.images].filter((image) => image.hasAttribute('src')).map((image) => image.decode()));
    });
    if (focus) {
      const box = await focus.boundingBox();
      if (!box || box.y < 64 || box.y + box.height > height) throw new Error(`Focus is outside screenshot: ${name} ${JSON.stringify(box)}`);
      shots[name] = box;
    } else {
      shots[name] = null;
    }
    await page.screenshot({path: join(output, `${name}.png`), animations: 'disabled'});
  }

  const mode = page.getByRole('combobox').first();
  await position(page.getByText('Execution Mode', {exact: true}), 155);
  await mode.click();
  await page.getByRole('option', {name: 'Sequential'}).waitFor();
  await shot('strategy', page.getByRole('option', {name: 'Sequential'}));
  await page.keyboard.press('Escape');

  const faceMethod = page.getByRole('button', {name: /face recognition/i});
  await faceMethod.click();
  await position(page.getByRole('heading', {name: 'Authentication Methods'}), 165);
  await shot('methods', faceMethod);
  await faceMethod.click();
  const faceCapture = page.getByRole('heading', {name: 'Face Capture'});
  const start = page.getByRole('button', {name: 'Start Camera', exact: true});
  const capture = page.getByRole('button', {name: 'Capture', exact: true});
  await position(faceCapture);
  await shot('face-ready', start);
  await start.click();
  await capture.waitFor();
  await page.evaluate(() => window.__demo.frame());
  await page.locator('img[alt="Camera preview"][src]').waitFor();
  await shot('face-preview', capture);
  await capture.click();
  await page.getByText('Unsaved', {exact: true}).waitFor();
  const unsaved = page.getByText('Unsaved', {exact: true});
  await position(unsaved, 635);
  await shot('face-pending', unsaved);
  await page.getByText('Face captured. Save to enroll it.').waitFor({state: 'hidden'});
  await page.getByRole('button', {name: 'Save', exact: true}).click();
  await page.getByText('Settings saved successfully!').waitFor();
  await page.getByRole('img', {name: 'Captured face'}).waitFor();
  if (await page.getByText('Unsaved', {exact: true}).count()) throw new Error('Face remained unsaved');
  const savedFace = page.getByRole('img', {name: 'Captured face'});
  await position(savedFace, 480);
  await shot('face-saved', savedFace);
  await page.getByText('Settings saved successfully!').waitFor({state: 'hidden'});

  await page.getByRole('button', {name: /fingerprint/i}).click();
  const enrollment = page.getByRole('heading', {name: 'Enroll New Finger'});
  const finger = page.getByRole('combobox').filter({hasText: 'Select Finger'});
  const enroll = page.getByRole('button', {name: 'Enroll Finger', exact: true});
  await position(enrollment, 360);
  await finger.click();
  const rightIndex = page.getByRole('option', {name: 'right index finger', exact: true});
  await rightIndex.click();
  await shot('finger-ready', enroll);
  await enroll.click();
  await page.waitForFunction(() => window.__demo.enrollmentPending());
  await page.evaluate(() => window.__demo.scan());
  await page.getByText(/Scan 1 complete/).waitFor();
  await shot('finger-scan', page.getByText(/Scan 1 complete/));
  await page.evaluate(() => window.__demo.completeEnrollment());
  await page.getByText('Right index finger enrolled!').waitFor();
  const registered = page.getByText('right index finger', {exact: true}).filter({visible: true});
  await registered.waitFor();
  await position(page.getByRole('heading', {name: 'Registered Fingers'}), 270);
  await shot('finger-done', registered);
  await page.getByText('Right index finger enrolled!').waitFor({state: 'hidden'});

  await page.getByRole('link', {name: 'AI Models'}).click();
  await page.getByRole('heading', {name: 'YOLOv8n Face'}).waitFor();
  await page.getByRole('heading', {name: 'EdgeFace S (gamma 0.5)'}).waitFor();
  await page.getByText('In Use', {exact: true}).first().waitFor();
  await page.evaluate(() => window.scrollTo(0, 0));
  await shot('models', page.getByRole('heading', {name: 'YOLOv8n Face'}));
  const result = await page.evaluate(() => ({saved: window.__demo.saveCount(), unexpected: window.__demo.unexpected}));
  if (result.saved !== 1 || result.unexpected.length || errors.length) {
    throw new Error(JSON.stringify({...result, errors}));
  }
  await writeFile(join(output, 'shots.json'), JSON.stringify(shots, null, 2) + '\n');
  console.log(`Captured ${Object.keys(shots).length} Biopass UI states.`);
} finally {
  await browser?.close();
  server?.close();
  await rm(scratch, {recursive: true, force: true});
}
