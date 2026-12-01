import {copyFile, mkdir} from 'node:fs/promises';

const project = new URL('../', import.meta.url);
const output = new URL('dist/', project);
const files = {
  'index.html': 'web/index.html',
  'site.css': 'web/site.css',
  'captions.vtt': 'web/captions.vtt',
  'logo.svg': 'public/logo.svg',
  'methods.png': 'public/captures/methods.png',
  'face-ready.png': 'public/captures/face-ready.png',
};

await mkdir(output, {recursive: true});
await Promise.all(Object.entries(files).map(([name, source]) =>
  copyFile(new URL(source, project), new URL(name, output)),
));
