const encoder = new TextEncoder();
const decoder = new TextDecoder();
const keyPurpose = encoder.encode('nexus-engine-developer-session-v1');
const sessionDuration = 30 * 60;
const secureHeaders = {
  'Cache-Control': 'no-store',
  'Content-Security-Policy': "default-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'",
  'Referrer-Policy': 'no-referrer',
  'X-Content-Type-Options': 'nosniff',
};

function encode(bytes) {
  return btoa(String.fromCharCode(...bytes)).replaceAll('+', '-').replaceAll('/', '_').replaceAll('=', '');
}

function decode(value) {
  return Uint8Array.from(atob(value.replaceAll('-', '+').replaceAll('_', '/')), char => char.charCodeAt(0));
}

function normalizeEmail(email) {
  return typeof email === 'string' ? email.trim().toLowerCase() : '';
}

async function isDeveloper(env, email) {
  if (!email) return false;
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', encoder.encode(email)));
  const fingerprint = Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('');
  return (env.DEVELOPER_EMAIL_HASHES ?? '').split(',').map(value => value.trim()).includes(fingerprint);
}

function fail(status, message) {
  return new Response(message, { status, headers: secureHeaders });
}

function key(env) {
  return crypto.subtle.importKey('raw', decode(env.SESSION_KEY), 'AES-GCM', false, ['encrypt', 'decrypt']);
}

async function authorize(url, env, context) {
  // Cloudflare supplies this context only after authenticating the protected request.
  if (!env.ACCESS_AUD || context.access?.aud !== env.ACCESS_AUD) return fail(403, 'Developer Access is required.');
  const identity = await context.access.getIdentity();
  const email = normalizeEmail(identity?.email);
  if (!email || email.length > 254) return fail(403, 'An authenticated email address is required.');
  const challenge = url.searchParams.get('challenge');
  if (!challenge || !/^[A-Za-z0-9_-]{43}$/.test(challenge)) return fail(400, 'Open sign-in from the Launcher.');
  const callbackPort = url.searchParams.get('port');
  const state = url.searchParams.get('state');
  const loopback = callbackPort !== null || state !== null;
  if (loopback && (!/^\d{4,5}$/.test(callbackPort ?? '') || Number(callbackPort) < 1024 ||
      Number(callbackPort) > 65535 || !/^[A-Za-z0-9_-]{43}$/.test(state ?? '')))
    return fail(400, 'Invalid Launcher callback.');

  // The code is opaque and usable only with the verifier retained by the Launcher that started sign-in.
  const expiry = Math.floor(Date.now() / 1000) + sessionDuration;
  const iv = crypto.getRandomValues(new Uint8Array(12));
  const payload = encoder.encode(JSON.stringify({ email, challenge, expiry }));
  const sealed = await crypto.subtle.encrypt({ name: 'AES-GCM', iv, additionalData: keyPurpose }, await key(env), payload);
  const code = `${encode(iv)}.${encode(new Uint8Array(sealed))}`;
  if (loopback) {
    // Only the port is supplied by the client; the redirect cannot target a remote host.
    const callback = new URL(`http://127.0.0.1:${callbackPort}/launcher-account`);
    callback.searchParams.set('state', state);
    callback.searchParams.set('code', code);
    return new Response(null, { status: 302, headers: { ...secureHeaders, Location: callback.href } });
  }
  return new Response(`<!doctype html><html lang="ja"><meta charset="utf-8"><title>NexusEngine 開発者認証</title>
    <h1>NexusEngine 開発者認証</h1>
    <p>連携コードをコピーし、開いたままのランチャーに貼り付けてください。</p>
    <label for="code">連携コード</label><br><textarea id="code" readonly rows="5" cols="64">${code}</textarea></html>`, {
    headers: { ...secureHeaders, 'Content-Type': 'text/html; charset=utf-8' },
  });
}

async function verifySession(request, env) {
  const length = Number(request.headers.get('Content-Length'));
  if (!Number.isInteger(length) || length <= 0 || length > 4096) return fail(400, 'Invalid session request.');
  const input = await request.json();
  const { code, verifier } = input ?? {};
  if (typeof code !== 'string' || code.length > 2048 || !/^[A-Za-z0-9_-]{16}\.[A-Za-z0-9_-]+$/.test(code) ||
      typeof verifier !== 'string' || !/^[A-Za-z0-9_-]{43}$/.test(verifier)) return fail(400, 'Invalid session request.');
  const [iv, sealed] = code.split('.');
  const sessionKey = await key(env);
  let grant;
  try {
    const payload = await crypto.subtle.decrypt({ name: 'AES-GCM', iv: decode(iv), additionalData: keyPurpose }, sessionKey, decode(sealed));
    grant = JSON.parse(decoder.decode(payload));
  } catch {
    return fail(403, 'Invalid developer session.');
  }
  const challenge = encode(new Uint8Array(await crypto.subtle.digest('SHA-256', encoder.encode(verifier))));
  if (grant.challenge !== challenge || grant.expiry <= Math.floor(Date.now() / 1000))
    return fail(403, 'Invalid Launcher session.');

  const role = await isDeveloper(env, grant.email) ? 'developer' : 'user';
  return Response.json({ role, email: grant.email, expiresAt: grant.expiry }, { headers: secureHeaders });
}

export default {
  async fetch(request, env, context) {
    const url = new URL(request.url);
    try {
      if (url.pathname === '/authorize' && request.method === 'GET') return await authorize(url, env, context);
      if (url.pathname === '/session' && request.method === 'POST') return await verifySession(request, env);
      return fail(404, 'Not found.');
    } catch (error) {
      return error instanceof SyntaxError ? fail(400, 'Invalid session request.') : fail(503, 'Developer authentication is unavailable.');
    }
  },
};
