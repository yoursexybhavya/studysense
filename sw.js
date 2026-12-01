const CACHE_NAME = 'studysense-pwa-v10';
const ASSETS = ['./', './index.html', './manifest.json', './icon.svg'];

self.addEventListener('install', (event) => {
  event.waitUntil(caches.open(CACHE_NAME).then((cache) => cache.addAll(ASSETS)));
  self.skipWaiting();
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches.keys()
      .then((keys) => Promise.all(keys.filter((k) => k !== CACHE_NAME).map((k) => caches.delete(k))))
      .then(() => self.clients.claim())
  );
});

self.addEventListener('fetch', (event) => {
  if (event.request.method !== 'GET') return;

  const urlStr = event.request.url;
  let url;
  try {
    url = new URL(urlStr);
  } catch (e) {
    return;
  }

  // Never intercept cross-origin, live ESP32 hardware calls, version/binary feeds, or cloud API requests
  if (url.origin !== self.location.origin) return;
  if (
    urlStr.includes('192.168.') ||
    url.pathname.startsWith('/api/') ||
    url.pathname === '/version.json' ||
    url.pathname === '/StudySense.apk' ||
    url.pathname === '/StudySense.ipa' ||
    url.pathname === '/status' ||
    url.pathname === '/config' ||
    url.pathname === '/timer' ||
    url.pathname === '/manual' ||
    url.pathname === '/connect' ||
    url.pathname === '/disconnect' ||
    url.pathname === '/profile/delete'
  ) {
    return;
  }

  event.respondWith(
    fetch(event.request)
      .then((res) => {
        if (res && res.ok && res.status === 200) {
          const clone = res.clone();
          caches.open(CACHE_NAME).then((cache) => cache.put(event.request, clone)).catch(() => {});
        }
        return res;
      })
      .catch(async () => {
        const cached = await caches.match(event.request);
        if (cached) return cached;
        if (event.request.mode === 'navigate') {
          const fallback = await caches.match('./index.html');
          if (fallback) return fallback;
        }
        return new Response('Offline', { status: 503, statusText: 'Service Unavailable' });
      })
  );
});
