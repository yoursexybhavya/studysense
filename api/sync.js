// Vercel Serverless Function: StudySense Cloud Sync Engine
// Persists and synchronizes user profiles, study timer history, and preferences across devices.

const MAX_BODY_BYTES = 64 * 1024;
const MAX_MEMORY_USERS = 500;
const MAX_PROFILES = 10;
const USER_ID_RE = /^[a-zA-Z0-9_-]{1,64}$/;
const FORBIDDEN_IDS = new Set(['__proto__', 'constructor', 'prototype']);
const ALLOWED_DEVICES = new Set(['iOS', 'Android', 'Web']);

const memoryStore = globalThis.__studysenseMemoryStore ??= new Map();

function sendJson(res, statusCode, body) {
  if (typeof res.status === 'function') res.status(statusCode);
  else res.statusCode = statusCode;
  res.setHeader('Content-Type', 'application/json; charset=utf-8');
  res.end(JSON.stringify(body));
}

function clampNumber(val, min, max, fallback) {
  const num = Number(val);
  if (!Number.isFinite(num)) return fallback;
  return Math.min(max, Math.max(min, Math.round(num)));
}

function isPlainObject(val) {
  return Boolean(val) && typeof val === 'object' && !Array.isArray(val);
}

function extractUserId(req) {
  const headerVal = req.headers && req.headers['x-user-id'];
  let raw = Array.isArray(headerVal) ? headerVal[0] : headerVal;

  if (!raw) {
    if (req.query && req.query.userId !== undefined) {
      raw = Array.isArray(req.query.userId) ? req.query.userId[0] : req.query.userId;
    } else {
      try {
        const parsedUrl = new URL(req.url || '/', 'http://localhost');
        raw = parsedUrl.searchParams.get('userId');
      } catch (e) {
        raw = null;
      }
    }
  }

  if (raw === undefined || raw === null) return { valid: true, userId: 'studysense_user' };
  const trimmed = String(raw).trim();
  if (!trimmed) return { valid: true, userId: 'studysense_user' };
  if (!USER_ID_RE.test(trimmed) || FORBIDDEN_IDS.has(trimmed)) {
    return { valid: false, userId: null };
  }
  return { valid: true, userId: trimmed };
}

async function readBody(req) {
  if (req.body !== undefined) {
    if (typeof req.body === 'string') {
      if (Buffer.byteLength(req.body, 'utf8') > MAX_BODY_BYTES) {
        const err = new Error('Payload too large');
        err.statusCode = 413;
        throw err;
      }
      return JSON.parse(req.body);
    }
    if (Buffer.isBuffer(req.body)) {
      if (req.body.length > MAX_BODY_BYTES) {
        const err = new Error('Payload too large');
        err.statusCode = 413;
        throw err;
      }
      return JSON.parse(req.body.toString('utf8'));
    }
    if (typeof req.body === 'object' && req.body !== null) {
      if (Buffer.byteLength(JSON.stringify(req.body), 'utf8') > MAX_BODY_BYTES) {
        const err = new Error('Payload too large');
        err.statusCode = 413;
        throw err;
      }
      return req.body;
    }
    const err = new Error('Invalid JSON payload');
    err.statusCode = 400;
    throw err;
  }

  const contentLength = Number(req.headers && req.headers['content-length']);
  if (Number.isFinite(contentLength) && contentLength > MAX_BODY_BYTES) {
    const err = new Error('Payload too large');
    err.statusCode = 413;
    throw err;
  }

  return new Promise((resolve, reject) => {
    const chunks = [];
    let totalBytes = 0;
    let settled = false;

    req.on('data', (chunk) => {
      if (settled) return;
      totalBytes += chunk.length;
      if (totalBytes > MAX_BODY_BYTES) {
        settled = true;
        const err = new Error('Payload too large');
        err.statusCode = 413;
        reject(err);
        return;
      }
      chunks.push(chunk);
    });

    req.on('end', () => {
      if (settled) return;
      settled = true;
      const raw = Buffer.concat(chunks).toString('utf8').trim();
      if (!raw) {
        const err = new Error('Invalid JSON payload');
        err.statusCode = 400;
        reject(err);
        return;
      }
      try {
        resolve(JSON.parse(raw));
      } catch (parseErr) {
        const err = new Error('Invalid JSON payload');
        err.statusCode = 400;
        reject(err);
      }
    });

    req.on('error', () => {
      if (settled) return;
      settled = true;
      const err = new Error('Failed to read request body');
      err.statusCode = 400;
      reject(err);
    });
  });
}

function parsePositiveId(v) {
  if (typeof v !== 'number' && (typeof v !== 'string' || v.trim() === '')) return null;
  const num = Number(v);
  return Number.isFinite(num) && num > 0 ? num : null;
}

function sanitizeProfiles(rawProfiles) {
  const usedIds = new Set();
  const baseNow = Date.now();
  return rawProfiles.slice(0, MAX_PROFILES).map((p, idx) => {
    if (!isPlainObject(p)) {
      const err = new Error('Each profile must be an object');
      err.statusCode = 400;
      throw err;
    }
    let safeId = parsePositiveId(p.id);
    if (safeId === null || usedIds.has(safeId)) {
      safeId = baseNow + idx;
      while (usedIds.has(safeId)) safeId += 1;
    }
    usedIds.add(safeId);
    const nameStr = typeof p.name === 'string' ? p.name.trim().slice(0, 40) : '';
    const espSlot = (typeof p.espSlot === 'number' && Number.isInteger(p.espSlot) && p.espSlot >= 0 && p.espSlot < 3)
      ? p.espSlot
      : undefined;
    const sanitized = {
      id: safeId,
      name: nameStr || 'Student',
      color: typeof p.color === 'string' && /^bg-[a-z0-9-]+$/.test(p.color) ? p.color : 'bg-cyan-600',
      studyMins: clampNumber(p.studyMins, 1, 180, 25),
      breakMins: clampNumber(p.breakMins, 1, 60, 5),
      minDist: clampNumber(p.minDist, 5, 200, 30),
      postureAlert: typeof p.postureAlert === 'boolean' ? p.postureAlert : true,
      buzzer: typeof p.buzzer === 'boolean' ? p.buzzer : true,
      led: typeof p.led === 'boolean' ? p.led : true,
      todayStudied: clampNumber(p.todayStudied, 0, 1440, 0)
    };
    if (espSlot !== undefined) sanitized.espSlot = espSlot;
    return sanitized;
  });
}

function getKvConfig() {
  const url = (process.env.KV_REST_API_URL || process.env.UPSTASH_REDIS_REST_URL || '').replace(/\/$/, '');
  const token = process.env.KV_REST_API_TOKEN || process.env.UPSTASH_REDIS_REST_TOKEN || '';
  return url && token ? { url, token } : null;
}

async function storageGet(userId, kv) {
  if (!kv) {
    return memoryStore.get(userId) || null;
  }
  const key = encodeURIComponent(`studysense:user:${userId}`);
  const r = await fetch(`${kv.url}/get/${key}`, {
    headers: { Authorization: `Bearer ${kv.token}` }
  });
  if (!r.ok) throw new Error(`KV GET ${r.status}`);
  const json = await r.json();
  if (!json || json.result === null || json.result === undefined) return null;
  return typeof json.result === 'string' ? JSON.parse(json.result) : json.result;
}

async function storageSet(userId, record, kv) {
  if (!kv) {
    if (!memoryStore.has(userId) && memoryStore.size >= MAX_MEMORY_USERS) {
      const oldestKey = memoryStore.keys().next().value;
      if (oldestKey !== undefined) memoryStore.delete(oldestKey);
    } else if (memoryStore.has(userId)) {
      memoryStore.delete(userId);
    }
    memoryStore.set(userId, record);
    return;
  }
  const key = encodeURIComponent(`studysense:user:${userId}`);
  const r = await fetch(`${kv.url}/set/${key}`, {
    method: 'POST',
    headers: {
      Authorization: `Bearer ${kv.token}`,
      'Content-Type': 'application/json'
    },
    body: JSON.stringify(record)
  });
  if (!r.ok) throw new Error(`KV SET ${r.status}`);
}

async function storageDelete(userId, kv) {
  if (!kv) {
    memoryStore.delete(userId);
    return;
  }
  const key = encodeURIComponent(`studysense:user:${userId}`);
  const r = await fetch(`${kv.url}/del/${key}`, {
    method: 'POST',
    headers: { Authorization: `Bearer ${kv.token}` }
  });
  if (!r.ok) throw new Error(`KV DEL ${r.status}`);
}

export default async function handler(req, res) {
  // Universal CORS headers for Web, PWA, iOS WKWebView, and Android WebView
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'GET, POST, DELETE, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type, Accept, x-user-id, Authorization');
  res.setHeader('Access-Control-Max-Age', '86400');
  res.setHeader('Cache-Control', 'no-store');

  if (req.method === 'OPTIONS') {
    if (typeof res.status === 'function') res.status(204);
    else res.statusCode = 204;
    res.end();
    return;
  }

  const { valid, userId } = extractUserId(req);
  if (!valid) {
    return sendJson(res, 400, { success: false, error: 'Invalid userId' });
  }

  const kv = getKvConfig();
  const persistence = kv ? 'kv' : 'memory';

  if (req.method === 'POST') {
    let payload;
    try {
      payload = await readBody(req);
    } catch (err) {
      const code = err.statusCode === 413 ? 413 : 400;
      return sendJson(res, code, { success: false, error: err.message || 'Invalid JSON payload' });
    }

    if (!isPlainObject(payload)) {
      return sendJson(res, 400, { success: false, error: 'Invalid JSON payload' });
    }

    if ('profiles' in payload && !Array.isArray(payload.profiles)) {
      return sendJson(res, 400, { success: false, error: 'profiles must be an array' });
    }

    let sanitizedProfiles;
    if (Array.isArray(payload.profiles)) {
      try {
        sanitizedProfiles = sanitizeProfiles(payload.profiles);
      } catch (err) {
        return sendJson(res, 400, { success: false, error: err.message || 'Invalid profiles' });
      }
    }

    try {
      const existing = (await storageGet(userId, kv)) || {};
      const activeIdRaw = 'activeProfileId' in payload ? payload.activeProfileId : existing.activeProfileId;
      const activeProfileId = parsePositiveId(activeIdRaw);
      const record = {
        profiles: sanitizedProfiles !== undefined ? sanitizedProfiles : (Array.isArray(existing.profiles) ? existing.profiles : []),
        activeProfileId,
        device: ALLOWED_DEVICES.has(payload.device) ? payload.device : (existing.device || 'Web'),
        userId,
        lastSyncedAt: new Date().toISOString()
      };
      if (typeof payload.lastSynced === 'string') {
        record.lastSynced = payload.lastSynced.slice(0, 64);
      } else if (typeof existing.lastSynced === 'string') {
        record.lastSynced = existing.lastSynced;
      }

      await storageSet(userId, record, kv);
      return sendJson(res, 200, {
        success: true,
        message: 'Data successfully synced to cloud server',
        data: record,
        persistence
      });
    } catch (err) {
      return sendJson(res, 502, { success: false, error: 'Upstream storage error', persistence });
    }
  }

  if (req.method === 'GET') {
    try {
      const data = await storageGet(userId, kv);
      return sendJson(res, 200, {
        success: true,
        exists: data !== null,
        data,
        persistence
      });
    } catch (err) {
      return sendJson(res, 502, { success: false, error: 'Upstream storage error', persistence });
    }
  }

  if (req.method === 'DELETE') {
    try {
      await storageDelete(userId, kv);
      return sendJson(res, 200, {
        success: true,
        deleted: true,
        persistence
      });
    } catch (err) {
      return sendJson(res, 502, { success: false, error: 'Upstream storage error', persistence });
    }
  }

  return sendJson(res, 405, { success: false, error: 'Method not allowed' });
}
