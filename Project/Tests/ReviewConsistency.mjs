// Run from any directory with node Project/Tests/ReviewConsistency.mjs.
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, resolve } from 'node:path';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';

const root = fileURLToPath(new URL('../', import.meta.url));
const read = name => readFileSync(resolve(root, name));
const json = name => JSON.parse(read(name));
const files = (folder, suffix) => readdirSync(resolve(root, folder), {recursive:true})
    .filter(name => name.endsWith(suffix)).sort();
const docs = files('Docs', '.md');
for (const name of docs) {
    const file = resolve(root, 'Docs', name);
    const text = read(file).toString();
    assert(!text.includes('C:\\MyProject\\'), name);
    for (const [, target] of text.matchAll(/\]\(([^\s)#]+)(?:#[^)]*)?\)/g)) {
        if (!target.includes(':')) assert(existsSync(resolve(dirname(file), target)), name + ' -> ' + target);
    }
}
// EngineContent is authoritative. Legacy paths and per-root UUID sidecars must remain valid.
const primary = 'EngineContent/Textures/Develop';
const legacy = 'Resources/Assets/Textures/Develop';
const textures = files(primary, '.png');
assert.deepEqual(textures, files(legacy, '.png'));
for (const name of textures) assert(read(primary+'/'+name).equals(read(legacy+'/'+name)), name);
const icons = json('Resources/Editor/Icons/IconSources.json');
for (const icon of icons) {
    const bytes = read('Resources/Editor/Icons/'+icon.target);
    assert.equal(createHash('sha256').update(bytes).digest('hex'), icon.sha256, icon.target);
    assert.equal(bytes.readUInt32BE(16), icon.width);
    assert.equal(bytes.readUInt32BE(20), icon.height);
}
// Every built-in key must map to a shipped PNG; aliases can deliberately
// reuse a texture, but a missing direct registration must not silently become a file glyph.
const iconRoot = 'Resources/Editor/Icons';
const pngs = files(iconRoot, '.png');
assert(icons.length <= 128, 'Built-in icon texture budget');
assert.deepEqual(icons.map(icon => icon.target).sort(), pngs);
const pngSet = new Set(pngs);
const definitions = read('Editor/Gui/Icons/EditorIcons.cpp').toString().split('const EditorIconDefinition definitions[] = {')[1].split('};')[0];
const ids = new Set();
for (const [, id, file, registered, substitute] of definitions.matchAll(/\{"([^"]+)", "([^"]+)", "([^"]*)", "([^"]*)"\}/g)) {
    assert(!ids.has(id), 'Duplicate icon key: '+id);
    ids.add(id);
    assert(pngSet.has(file), 'Missing PNG: '+id);
    for (const alias of [registered, substitute]) {
        if (alias) assert(pngSet.has(alias+'.png'), 'Missing icon alias: '+id+' -> '+alias);
    }
}
for (const png of pngs) assert(ids.has(png.slice(0,-4)), 'Unregistered PNG: '+png);
const byName = new Map(icons.map(icon => [icon.target, icon]));
const newSymbols = {
    'project.reloadCpp.png':'construction',
    'runtime.changes.png':'difference', 'runtime.reset.png':'settings_backup_restore',
    'details.pin.png':'keep', 'details.unpin.png':'keep_off',
    'asset.batchEdit.png':'edit_note', 'asset.health.png':'fact_check',
    'asset_prefab.png':'category', 'place.sphere.png':'circle',
    'place.plane.png':'crop_square', 'place.cone.png':'change_history'
};
for (const [name, symbol] of Object.entries(newSymbols)) {
    const icon = byName.get(name);
    assert.equal(icon.symbol, symbol);
    assert.equal(icon.license, 'Apache-2.0');
    assert.equal(icon.sourceCommit, '10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7');
    assert.equal(icon.sourceFile, 'MaterialSymbolsSource/'+symbol+'_24px.svg');
    assert.equal(icon.source, 'https://raw.githubusercontent.com/google/material-design-icons/'+icon.sourceCommit+'/symbols/web/'+symbol+'/materialsymbolsoutlined/'+symbol+'_24px.svg');
    assert.equal(createHash('sha256').update(read(iconRoot+'/'+icon.sourceFile)).digest('hex'), icon.sourceSvgSha256);
    assert.equal(icon.monochrome, true);
    assert.deepEqual(icon.variants, name === 'asset_prefab.png' ? [24,72,256] : [24,72]);
}
assert(definitions.includes('{"project.reloadCSharp", "project.reloadCpp.png", "", ""}'));
assert(!pngSet.has('project.reloadCSharp.png'), 'Use the shared construction icon');
for (const name of ['play.start.png','play.resume.png','play.pause.png','play.stop.png']) {
    assert.notEqual(byName.get('project.reloadCpp.png').sha256, byName.get(name).sha256);
}
assert(existsSync(resolve(root, iconRoot, 'MaterialSymbols.LICENSE.txt')));
const releases = Object.values(json('Website/published-assets.json'));
for (const version of ['1.3.4', '1.4.3']) {
    const item = releases.find(value => value.version === version);
    assert(item?.changes && !item.changes.includes('Ã') && !item.changes.endsWith('のインストーラー'), version);
}
const state = json('Website/deployment-status.json');
assert.equal(state.latest_sdk_publication.version, state.latest_sdk_version);
assert.equal(state.latest_sdk_publication.public_sdk_versions, state.public_sdk_versions);
assert(state.verified_versions.includes(state.latest_sdk_version));
console.log('PASS', docs.length, 'Markdown files,', textures.length, 'texture pairs,', icons.length, 'icons and deployment status');
