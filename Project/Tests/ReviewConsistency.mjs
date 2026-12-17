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
