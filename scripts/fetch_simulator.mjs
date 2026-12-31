#!/usr/bin/env node
// ============================================================================
// Fetches the latest published build of the personal loadout simulator
// (yeci-crypto/nrftw-simulator, GitHub Pages = latest published release) into
// src/slim_simulator.html so every slim build embeds the newest version.
// Uses ETag revalidation; if the network is unavailable it keeps the existing
// downloaded copy so offline builds still work.
// Usage: node scripts/fetch_simulator.mjs [--force]
// ============================================================================
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(__dirname, '..');
const outFile = path.join(root, 'src', 'slim_simulator.html');
const etagFile = outFile + '.etag';
const force = process.argv.includes('--force');
const SOURCES = [
  'https://yeci-crypto.github.io/nrftw-simulator/index.html',
  'https://raw.githubusercontent.com/yeci-crypto/nrftw-simulator/main/index.html',
];

function validSimulatorHtml(buf) {
  if (!buf || buf.length < 500000) return false;
  const head = buf.subarray(0, 4096).toString('utf8').toLowerCase();
  const tail = buf.subarray(Math.max(0, buf.length - 8192)).toString('utf8').toLowerCase();
  return (head.includes('<!doctype html') || head.includes('<html')) && tail.includes('</html>');
}

async function tryFetch(url) {
  const headers = { 'User-Agent': 'nrfw-slim-build/1.0' };
  const haveFile = fs.existsSync(outFile) && validSimulatorHtml(fs.readFileSync(outFile));
  const cachedEtag = haveFile && !force && fs.existsSync(etagFile)
    ? fs.readFileSync(etagFile, 'utf8').trim()
    : '';
  if (cachedEtag) headers['If-None-Match'] = cachedEtag;

  const res = await fetch(url, { headers, redirect: 'follow' });
  if (res.status === 304) return { status: 'cached' };
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  const buf = Buffer.from(await res.arrayBuffer());
  if (!validSimulatorHtml(buf)) throw new Error(`invalid payload (${buf.length} bytes)`);
  fs.writeFileSync(outFile, buf);
  const etag = res.headers.get('etag');
  if (etag) fs.writeFileSync(etagFile, etag);
  return { status: 'updated', size: buf.length };
}

for (const url of SOURCES) {
  try {
    const r = await tryFetch(url);
    console.log(r.status === 'updated'
      ? `[simulator] updated -> src/slim_simulator.html (${r.size} bytes) from ${url}`
      : `[simulator] up to date (${url})`);
    process.exit(0);
  } catch (e) {
    console.warn(`[simulator] ${url} failed: ${e.message}`);
  }
}

if (fs.existsSync(outFile) && validSimulatorHtml(fs.readFileSync(outFile))) {
  console.warn('[simulator] network unavailable; reusing existing src/slim_simulator.html');
  process.exit(0);
}
// Fresh clone offline: ship a tiny placeholder so the build still succeeds.
// The app fetches the real simulator page in the background on first launch.
const placeholder = `<!doctype html>
<html lang="zh-CN">
<head><meta charset="utf-8"><title>恶意不息配装模拟器</title></head>
<body style="background:#141314;color:#e8e4e1;font-family:system-ui,sans-serif;padding:32px">
<h1>恶意不息配装模拟器</h1>
<p>首次构建时未能联网下载完整模拟器页面（约 4 MB）。</p>
<p>请保持网络畅通后重新启动小地图程序，程序会自动在后台下载最新模拟器并缓存到本地；再次点击模拟器按钮即可打开。</p>
</body></html>
`;
fs.writeFileSync(outFile, placeholder);
console.warn('[simulator] network unavailable and no cached page; wrote offline placeholder -> src/slim_simulator.html');
process.exit(0);
