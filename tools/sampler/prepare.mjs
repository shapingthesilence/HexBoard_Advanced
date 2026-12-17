// Sync owns pure browser/Node preparation. Keep only this checkout adapter here.
import { dirname, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
const source = process.env.WEB_SOURCE
  ? resolve(process.env.WEB_SOURCE)
  : resolve(dirname(fileURLToPath(import.meta.url)), '../../../HexBoard');
let preparation;
try {
  preparation = await import(pathToFileURL(resolve(source, 'web/src/advanced/synth/sampler/prepare.mjs')));
} catch (cause) {
  throw new Error(`Cannot load Sync sampler preparation from ${source}. Set WEB_SOURCE to the HexBoard checkout root.`, { cause });
}
export const { rate, magic, crc32, downsample, resample, wav, suggestRoot, preparePatch } = preparation;
