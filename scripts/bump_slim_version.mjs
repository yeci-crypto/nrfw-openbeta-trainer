#!/usr/bin/env node
// Bumps the slim-only version (src/slim_diag.cpp kVersion + README_SLIM.md examples)
// without touching upstream-owned version files. Usage: node scripts/bump_slim_version.mjs X.Y.Z
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const diag = path.join(root, 'src', 'slim_diag.cpp');
const readme = path.join(root, 'README_SLIM.md');
const raw = (process.argv[2] || '').trim();
if (!/^\d+\.\d+\.\d+$/.test(raw)) {
  console.error('Usage: node scripts/bump_slim_version.mjs X.Y.Z');
  process.exit(2);
}
let d = fs.readFileSync(diag, 'utf8');
const verRe = /(constexpr const wchar_t\*\s+kVersion\s*=\s*L")[^"]+(";)/;
if (!verRe.test(d)) {
  console.error('kVersion not found in src/slim_diag.cpp');
  process.exit(1);
}
d = d.replace(verRe, `$1${raw}-slim$2`);
fs.writeFileSync(diag, d, 'utf8');

let r = fs.readFileSync(readme, 'utf8');
let count = 0;
r = r.replace(/`v\d+\.\d+\.\d+( 已是最新版本)`/g, (_, tail) => { count++; return `\`v${raw}${tail}\``; });
r = r.replace(/("version":\s*")\d+\.\d+\.\d+(")/g, (_, a, b) => { count++; return `${a}${raw}${b}`; });
r = r.replace(/(NRFW_Slim_Trainer_v)\d+\.\d+\.\d+(\.exe)/g, (_, a, b) => { count++; return `${a}${raw}${b}`; });
fs.writeFileSync(readme, r, 'utf8');
console.log(`Updated slim version to ${raw}: src/slim_diag.cpp, README_SLIM.md (${count} refs)`);
