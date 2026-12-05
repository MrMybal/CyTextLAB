import { randomUUID } from 'node:crypto';
import { readFile, unlink, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { buildSite } from './node_modules/cydoc/tools/build.mjs';

const config = JSON.parse(await readFile(new URL('cydoc.config.json', import.meta.url), 'utf8'));
const path = fileURLToPath(new URL(`../.cydoc-${randomUUID()}.json`, import.meta.url));
await writeFile(path, JSON.stringify({
  ...config,
  content: `.CyDocBuild/${config.content}`,
  assets: `.CyDocBuild/${config.assets}`,
  out: 'Documentation',
}), { flag: 'wx' });
try {
  await buildSite(path);
} finally {
  await unlink(path);
}
