import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createHash, randomBytes } from 'node:crypto';
import worker from '../developer-auth/worker.mjs';

const origin = 'https://auth.example.test';
const email = 'developer@example.test';
const env = {
  ACCESS_AUD: 'developer-app',
  DEVELOPER_EMAIL_HASHES: createHash('sha256').update(email).digest('hex'),
  SESSION_KEY: randomBytes(32).toString('base64url'),
};
const verifier = randomBytes(32).toString('base64url');
const challenge = createHash('sha256').update(verifier).digest('base64url');
const authorize = new Request(`${origin}/authorize?challenge=${challenge}`);
const context = { access: { aud: env.ACCESS_AUD, getIdentity: async () => ({ email }) } };

function session(code, proof) {
  const body = JSON.stringify({ code, verifier: proof });
  return new Request(`${origin}/session`, {
    method: 'POST',
    body,
    headers: { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body).toString() },
  });
}

test('authorization requires an email authenticated for the protected application', async () => {
  const header = new Request(authorize, { headers: { 'Cf-Access-Authenticated-User-Email': email } });
  assert.equal((await worker.fetch(header, env, {})).status, 403);
  assert.equal((await worker.fetch(authorize, env, { access: { ...context.access, aud: 'other' } })).status, 403);
  assert.equal((await worker.fetch(authorize, env, { access: { ...context.access, getIdentity: async () => ({}) } })).status, 403);
});

test('only the initiating Launcher can redeem a valid code, and revocation takes effect on the next check', async () => {
  const signIn = await worker.fetch(authorize, env, context);
  assert.equal(signIn.status, 200);
  assert.equal(signIn.headers.get('Cache-Control'), 'no-store');
  const html = await signIn.text();
  assert.ok(!html.includes(email));
  const [, code] = html.match(/<textarea[^>]+>([\w.-]+)<\/textarea>/);

  const accepted = await worker.fetch(session(code, verifier), env, {});
  assert.equal(accepted.status, 200);
  const identity = await accepted.json();
  assert.equal(identity.role, 'developer');
  assert.equal(identity.email, email);
  assert.ok(identity.expiresAt > Date.now() / 1000);

  const [iv, sealed] = code.split('.');
  const ciphertext = Buffer.from(sealed, 'base64url');
  ciphertext[0] ^= 1;
  const altered = `${iv}.${ciphertext.toString('base64url')}`;
  assert.equal((await worker.fetch(session(altered, verifier), env, {})).status, 403);
  assert.equal((await worker.fetch(session(code, randomBytes(32).toString('base64url')), env, {})).status, 403);
  const demoted = await worker.fetch(session(code, verifier), { ...env, DEVELOPER_EMAIL_HASHES: '' }, {});
  assert.equal((await demoted.json()).role, 'user');
});

test('a general account can complete sign-in by redirecting to the initiating Launcher', async () => {
  const state = randomBytes(32).toString('base64url');
  const url = `${origin}/authorize?challenge=${challenge}&port=54032&state=${state}`;
  const accountContext = { access: { ...context.access, getIdentity: async () => ({ email: 'player@example.test' }) } };
  const signIn = await worker.fetch(new Request(url), env, accountContext);
  assert.equal(signIn.status, 302);
  const callback = new URL(signIn.headers.get('Location'));
  assert.equal(callback.origin, 'http://127.0.0.1:54032');
  assert.equal(callback.pathname, '/launcher-account');
  assert.equal(callback.searchParams.get('state'), state);
  const result = await worker.fetch(session(callback.searchParams.get('code'), verifier), env, {});
  assert.equal((await result.json()).role, 'user');
  assert.equal((await worker.fetch(new Request(url.replace('54032', '80')), env, accountContext)).status, 400);
});
