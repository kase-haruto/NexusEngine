import test from 'node:test';
import assert from 'node:assert/strict';
import { within, renderDoc, publishedDownload, launcherCatalog } from '../scripts/build.mjs';
import { readFile } from 'node:fs/promises';
const item = { key: 'engines/nexus-1.1.1-Release.zip', bytes: 123, sha256: 'a'.repeat(64) };
const asset = { url: 'https://github.com/kase-haruto/NexusEngine/releases/download/distribution-abcdef012345/nexus-1.1.1-Release.zip', bytes: 123, sha256: item.sha256 };
test('launcher versions retain old installers, reject duplicates and exclude unpublished setups', () => {
  const key = `launcher/${'a'.repeat(64)}/launcherSetup.exe`;
  const setup = { key, bytes: 123, sha256: 'a'.repeat(64), version: '1.2.0', changes: '既存プロジェクトのエンジン移行機能を追加。' };
  const uploaded = { ...asset, url: asset.url.replace('nexus-1.1.1-Release.zip', 'launcherSetup.exe'), version: '1.2.0' };
  assert.deepEqual(launcherCatalog(setup, {}), []);
  const catalog = launcherCatalog(setup, { [key]: uploaded });
  assert.equal(catalog.length, 1);
  assert.equal(catalog[0].id, 'nexus-launcher');
  assert.equal(catalog[0].version, '1.2.0');
  assert.equal(catalog[0].changes, setup.changes);
  assert.throws(() => launcherCatalog({ ...setup, changes: { value: 'text', PSPath: 'local-path' } }, { [key]: uploaded }), /plain text/);
  assert.equal(launcherCatalog(null, { [key]: { ...uploaded, changes: setup.changes } })[0].changes, setup.changes);
  const oldKey = `launcher/${'b'.repeat(64)}/launcherSetup.exe`;
  const old = { ...uploaded, sha256: 'b'.repeat(64), version: '1.1.0' };
  assert.deepEqual(launcherCatalog(setup, { [key]: uploaded, [oldKey]: old }).map(r => r.version), ['1.2.0', '1.1.0']);
  assert.throws(() => launcherCatalog(setup, { [key]: uploaded, [oldKey]: { ...old, version: '1.2.0' } }));
  assert.match(launcherCatalog(null, { [oldKey]: { ...old, version: undefined } })[0].version, /^1\.0\.0-b{12}$/);
});
test('only an uploaded GitHub asset matching the local checksum and size becomes downloadable', () => {
  assert.equal(publishedDownload(item, {}).available, false);
  assert.equal(publishedDownload(item, { [item.key]: asset }).available, true);
  for (const changed of [{ bytes: 122 }, { sha256: 'b'.repeat(64) }, { url: 'http://github.com/file.zip' }, { url: asset.url.replace('github.com', 'github.com.evil.example') }, { url: asset.url.replace('kase-haruto', 'other-owner') }]) {
    assert.throws(() => publishedDownload(item, { [item.key]: { ...asset, ...changed } }));
  }
});
test('packaging refuses traversal and absolute package paths', () => {
  assert.throws(() => within('C:/release', '../outside.zip'));
  assert.throws(() => within('C:/release', 'C:/outside.zip'));
  assert.match(within('C:/release', 'v1/package.zip'), /package.zip$/);
});
test('documentation removes executable HTML and rewrites internal markdown links', () => {
  const html = renderDoc('# Title\n\n[Guide](GamepadInputREADME.md)\n\n<script>alert(1)</script>\n\n[x](javascript:alert(1))');
  assert.match(html, /<h1 id="title">Title<\/h1>/); assert.match(html, /href="GamepadInputREADME.html"/);
  assert.doesNotMatch(html, /<script|javascript:/);
});
test('documentation headings support Japanese contents links and disambiguate duplicate titles', () => {
  const html = renderDoc('[入力へ](#7-入力)\n\n## 7. 入力\n\n## 7. 入力\n\n## <script>alert(1)</script>');
  assert.match(decodeURI(html), /href="#7-入力"/);
  assert.match(html, /id="7-入力"/);
  assert.match(html, /id="7-入力-1"/);
  assert.doesNotMatch(html, /<script|onclick=/);
});
test('hosting deploys only static assets and has no usage-billed storage bindings', async () => {
  const config = JSON.parse(await readFile(new URL('../wrangler.jsonc', import.meta.url), 'utf8'));
  assert.equal(config.main, undefined);
  assert.equal(config.assets.directory, './dist');
  for (const binding of ['r2_buckets', 'kv_namespaces', 'd1_databases', 'durable_objects']) assert.equal(config[binding], undefined);
});
