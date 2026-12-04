import { createHash } from 'node:crypto';
import { readFile } from 'node:fs/promises';
const origin = process.env.NEXUS_SITE_ORIGIN || 'https://nexus-engine.nexus-engine-website.workers.dev';
const get = async path => {
  const url = new URL(path, origin);
  // A fresh URL bypasses edge caches that may still serve the previous deployment.
  url.searchParams.set('verify', Date.now().toString());
  const response = await fetch(url, { cache: 'no-store' });
  if (!response.ok) throw new Error(`HTTP ${response.status}: ${path}`);
  return response.json();
};
async function verifyCatalogs() {
  const setupCatalog = await get('/launcher-releases.json');
  const expectedSetups = JSON.parse(await readFile(new URL('../dist/launcher-releases.json', import.meta.url), 'utf8'));
  if (setupCatalog.schemaVersion !== 1 || setupCatalog.releases.length !== expectedSetups.releases.length || expectedSetups.releases.some(item => !setupCatalog.releases.some(actual => actual.id === item.id && actual.version === item.version && actual.url === item.url && actual.sha256 === item.sha256 && actual.bytes === item.bytes && actual.changes === item.changes))) {
    throw new Error('Public launcher version catalog does not match this deployment.');
  }
  const catalog = await get('/data/catalog.json');
  const launcherCatalog = await get('/releases.json');
  // 公開直後の古いカタログ同士が一致しても、新版の検証成功とはしない。
  // 今回生成した配布一覧そのものを基準にして、全版とsetupの反映を確認する。
  const expected = JSON.parse(await readFile(new URL('../dist/data/catalog.json', import.meta.url), 'utf8'));
  const expectedFiles = [...expected.releases, expected.launcher];
  const publicFiles = [...catalog.releases, catalog.launcher];
  if (expectedFiles.length !== publicFiles.length || expectedFiles.some(item => {
    return !publicFiles.some(published => {
      return published?.key === item.key && published.available && published.url === item.url && published.sha256 === item.sha256 && published.bytes === item.bytes;
    });
  })) {
    throw new Error('Public catalog does not match this deployment. Wait for propagation and verify again.');
  }
  if (!catalog.launcher?.available || !catalog.releases.length || launcherCatalog.schemaVersion !== 1 || launcherCatalog.releases.length !== catalog.releases.length || catalog.releases.some(item => !launcherCatalog.releases.some(r => r.id === item.id && r.version === item.version && r.sha256 === item.sha256 && r.url === item.url))) throw new Error('Public catalog is incomplete.');
  return catalog;
}
let catalog;
for (let attempt = 1; attempt <= 6; attempt++) {
  try {
    catalog = await verifyCatalogs();
    break;
  } catch (error) {
    if (attempt === 6) throw error;
    console.log(`Waiting for public catalog propagation (${attempt}/6): ${error.message}`);
    await new Promise(resolve => setTimeout(resolve, 5000));
  }
}
const version = process.env.NEXUS_PUBLISH_VERSION;
const downloads = process.env.NEXUS_PUBLISH_LAUNCHER_ONLY === '1' ? [catalog.launcher] : version ? catalog.releases.filter(item => item.version === version) : [...catalog.releases, catalog.launcher];
if (version && downloads.length !== 1) throw new Error('New SDK is missing or ambiguous.');
if (version && process.env.NEXUS_LAUNCHER_SETUP) downloads.push(catalog.launcher);
for (const item of downloads) {
  if (!item.available || !item.url.startsWith('https://github.com/kase-haruto/NexusEngine/releases/download/')) throw new Error('Invalid download address.');
  const response = await fetch(item.url);
  if (!response.ok) throw new Error(`Download failed: HTTP ${response.status}`);
  const hash = createHash('sha256'); let bytes = 0;
  for await (const chunk of response.body) { hash.update(chunk); bytes += chunk.length; }
  if (bytes !== item.bytes || hash.digest('hex') !== item.sha256) throw new Error('Public download hash or size mismatch.');
  console.log(`Public download verified: ${item.version || 'Launcher setup'} (${bytes} bytes)`);
}
console.log(`Verified site catalogs and ${downloads.length} public download(s): ${origin}`);
