import { cp, mkdir, mkdtemp, readFile } from 'node:fs/promises';
import { basename, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildSite } from './node_modules/cydoc/tools/build.mjs';

const toolchain = JSON.parse(await readFile(new URL('node_modules/cydoc/package.json', import.meta.url), 'utf8'));
if (toolchain.version !== '0.2.0') throw new Error('Install CyDoc 0.2.0 before generating the manual.');

const outputParent = fileURLToPath(new URL('../out/', import.meta.url));
await mkdir(outputParent, { recursive: true });
const stage = await mkdtemp(join(outputParent, 'cydoc-'));
await buildSite(fileURLToPath(new URL('cydoc.config.json', import.meta.url)), {
  out: `../out/${basename(stage)}`,
});
await cp(join(stage, 'DocData'), fileURLToPath(new URL('../Documentation/DocData', import.meta.url)), {
  recursive: true,
});
