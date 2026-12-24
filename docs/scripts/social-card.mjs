// Draws public/social-card.png, the image other sites show for a link to this
// one, in the site's own fonts and colors. Run it after changing either:
//   npm run social-card
import { readFile } from 'node:fs/promises';
import { chromium } from '@playwright/test';

const root = new URL('../', import.meta.url);
const font = async (name) =>
  `data:font/woff2;base64,${(await readFile(new URL(`node_modules/@fontsource-variable/${name}`, root))).toString('base64')}`;
const next = await font(
  'atkinson-hyperlegible-next/files/atkinson-hyperlegible-next-latin-wght-normal.woff2',
);
const mono = await font(
  'atkinson-hyperlegible-mono/files/atkinson-hyperlegible-mono-latin-wght-normal.woff2',
);

const cells = Array.from({ length: 8 }, (_, i) => {
  const kind = i < 4 ? 'live' : i === 4 ? 'trap' : 'gap';
  return `<i class="${kind}">${i < 4 ? '0' : ''}</i>`;
}).join('');

const html = `<!doctype html><style>
@font-face { font-family: Next; src: url(${next}); font-weight: 200 800; }
@font-face { font-family: Mono; src: url(${mono}); font-weight: 200 800; }
* { box-sizing: border-box; margin: 0; }
body { width: 1200px; height: 630px; padding: 68px 76px; background: #fff; color: #12172b;
  font-family: Next; display: flex; flex-direction: column; }
header { display: flex; align-items: center; gap: 18px; font-size: 42px; font-weight: 700;
  letter-spacing: -0.015em; }
h1 { margin-top: 52px; font-size: 88px; line-height: 1.06; letter-spacing: -0.03em; }
.memory { display: flex; gap: 8px; margin-top: auto; }
.memory i { flex: 1; height: 76px; border-radius: 6px; font: 30px/76px Mono; text-align: center; }
.live { background: #dbe2fa; }
.gap, .trap { background: repeating-linear-gradient(135deg, #fff 0 9px, #d5dbe9 9px 10.5px); }
.gap { box-shadow: inset 0 0 0 1.5px #d5dbe9; }
.trap { background-color: #fdecea; box-shadow: inset 0 0 0 4px #c22a21;
  background-image: repeating-linear-gradient(135deg, #fdecea 0 9px, #f2b9b4 9px 10.5px); }
p { margin-top: 24px; font: 28px Mono; color: #59637d; }
b { color: #c22a21; }
</style>
<header><svg viewBox="0 0 32 32" width="58" height="58"><path fill="#3249b3" d="M7 2h5v16.5H7zM7 26.5h5V30H7zM2 7h3.5v5H2zM13.5 7H30v5H13.5zM2 20h16.5v5H2zM26.5 20H30v5h-3.5z"/><path fill="#d63a30" d="M20 2h5v3.5h-5zM20 13.5h5V30h-5z"/></svg>WeaveC</header>
<h1>Memory safety for the C and C++ you already have</h1>
<div class="memory">${cells}</div>
<p>weavec: <b>heap-buffer-overflow</b> at vec.c:9:43</p>`;

const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1200, height: 630 } });
await page.setContent(html);
await page.evaluate(() => document.fonts.ready);
await page.screenshot({ path: new URL('public/social-card.png', root).pathname });
await browser.close();
