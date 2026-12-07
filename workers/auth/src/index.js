const encoder = new TextEncoder();
const attempts = new Map();
const WINDOW_MS = 10 * 60 * 1000;
const MAX_ATTEMPTS = 5;

function json(data, status = 200) {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "content-type": "application/json; charset=utf-8",
      "cache-control": "no-store, max-age=0",
      "pragma": "no-cache",
      "x-content-type-options": "nosniff",
      "referrer-policy": "no-referrer",
      "content-security-policy": "default-src 'none'; frame-ancestors 'none'",
    },
  });
}

function base64url(bytes) {
  let binary = "";
  for (const byte of bytes) binary += String.fromCharCode(byte);
  return btoa(binary).replace(/=/g, "").replace(/\+/g, "-").replace(/\//g, "_");
}

function constantTimeEqual(a, b) {
  const aa = encoder.encode(a);
  const bb = encoder.encode(b);
  let diff = aa.length ^ bb.length;
  const length = Math.max(aa.length, bb.length);
  for (let i = 0; i < length; i++) diff |= (aa[i] || 0) ^ (bb[i] || 0);
  return diff === 0;
}

async function makeToken(username, secret) {
  const now = Math.floor(Date.now() / 1000);
  const payload = base64url(encoder.encode(JSON.stringify({
    sub: username,
    iat: now,
    exp: now + 12 * 60 * 60,
    aud: "frost-cli",
  })));
  const key = await crypto.subtle.importKey(
    "raw", encoder.encode(secret), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]
  );
  const signature = await crypto.subtle.sign("HMAC", key, encoder.encode(payload));
  return payload + "." + base64url(new Uint8Array(signature));
}


function decodeBase64url(value) {
  const normalized = value.replace(/-/g, "+").replace(/_/g, "/");
  const padded = normalized + "=".repeat((4 - normalized.length % 4) % 4);
  return Uint8Array.from(atob(padded), c => c.charCodeAt(0));
}
async function validToken(token, secret) {
  if (typeof token !== "string" || token.length > 1024) return false;
  const parts = token.split(".");
  if (parts.length !== 2) return false;
  try {
    const key = await crypto.subtle.importKey(
      "raw", encoder.encode(secret), { name: "HMAC", hash: "SHA-256" }, false, ["verify"]
    );
    const signatureValid = await crypto.subtle.verify("HMAC", key, decodeBase64url(parts[1]), encoder.encode(parts[0]));
    if (!signatureValid) return false;
    const payload = JSON.parse(new TextDecoder().decode(decodeBase64url(parts[0])));
    return payload.aud === "frost-cli" && payload.sub &&
      Number.isInteger(payload.exp) && payload.exp > Math.floor(Date.now() / 1000);
  } catch { return false; }
}
function rateLimit(ip) {
  const now = Date.now();
  const entry = attempts.get(ip);
  if (!entry || now - entry.started > WINDOW_MS) {
    attempts.set(ip, { started: now, count: 1 });
    return false;
  }
  entry.count++;
  return entry.count > MAX_ATTEMPTS;
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (request.method === "GET" && url.pathname === "/health") {
      return json({ service: "Frost-Cli authentication", status: "online" });
    }
    if (request.method === "POST" && url.pathname === "/session") {
      if (!env.AUTH_SECRET) return json({ error: "Authentication service is not configured" }, 503);
      let sessionBody;
      try { sessionBody = await request.json(); } catch { return json({ error: "Invalid request" }, 400); }
      if (await validToken(sessionBody?.token, env.AUTH_SECRET)) return json({ valid: true });
      return json({ valid: false }, 401);
    }
    if (request.method !== "POST" || url.pathname !== "/login") {
      return json({ error: "Not found" }, 404);
    }

    if (!env.AUTH_SECRET) {
      return json({ error: "Authentication signing secret is not configured" }, 503);
    }

    const ip = request.headers.get("CF-Connecting-IP") || "unknown";
    if (rateLimit(ip)) return json({ error: "Too many attempts. Try again later." }, 429);

    const length = Number(request.headers.get("content-length") || 0);
    if (length > 2048) return json({ error: "Invalid request" }, 400);

    let body;
    try {
      body = await request.json();
    } catch {
      return json({ error: "Invalid request" }, 400);
    }
    if (!body || typeof body.username !== "string" || typeof body.password !== "string" ||
        body.username.length > 64 || body.password.length > 256) {
      return json({ error: "Invalid request" }, 400);
    }

    const testLogin = body.username.trim().toLowerCase() === "plutana-eng" && body.password === "1"; // TEST LOGIN: comment out this line to disable
    const configuredAdmin = typeof env.ADMIN_USERNAME === "string" && typeof env.ADMIN_PASSWORD === "string";
    const valid = testLogin || (configuredAdmin &&
      constantTimeEqual(body.username.trim().toLowerCase(), env.ADMIN_USERNAME.trim().toLowerCase()) &&
      constantTimeEqual(body.password.trim(), env.ADMIN_PASSWORD.trim()));
    if (!valid) return json({ error: "Invalid username or password" }, 401);

    attempts.delete(ip);
    const token = await makeToken(testLogin ? body.username.trim() : env.ADMIN_USERNAME, env.AUTH_SECRET);
    return json({ token, expires_in: 43200 });
  },
};
