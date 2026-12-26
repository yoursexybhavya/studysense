import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import vm from 'node:vm';
import os from 'node:os';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, '..');

async function runNodeVmAndApiAssertions() {
  const html = fs.readFileSync(path.join(REPO_ROOT, 'index.html'), 'utf8');
  const scriptMatch = html.match(/<script>([\s\S]*?)<\/script>/);
  assert.ok(scriptMatch, 'Script block missing in index.html');
  const jsCode = scriptMatch[1];

  const elements = new Map();
  function makeClassList(initial = '') {
    const set = new Set(String(initial).split(/\s+/).filter(Boolean));
    return {
      add: (...cls) => cls.forEach((c) => set.add(c)),
      remove: (...cls) => cls.forEach((c) => set.delete(c)),
      toggle: (c, force) => (force === undefined ? (set.has(c) ? set.delete(c) : set.add(c)) : (force ? set.add(c) : set.delete(c))),
      contains: (c) => set.has(c),
      toString: () => [...set].join(' '),
    };
  }
  function makeElement(id, tag = 'div', className = '', defaultValue = '') {
    const listeners = {};
    const attrs = {};
    const cl = makeClassList(className);
    return {
      id,
      tagName: tag.toUpperCase(),
      get className() { return cl.toString(); },
      set className(v) {
        const next = makeClassList(v);
        Object.assign(cl, next);
      },
      classList: cl,
      innerText: '',
      innerHTML: '',
      value: defaultValue,
      checked: true,
      dataset: {},
      style: {},
      scrollTop: 0,
      focus() {},
      closest: () => null,
      querySelector: () => ({ className: '' }),
      getAttribute: (k) => attrs[k] ?? null,
      setAttribute: (k, v) => { attrs[k] = String(v); },
      addEventListener: (ev, fn) => { (listeners[ev] ||= []).push(fn); },
      getContext: () => ({ clearRect: () => {}, drawImage: () => {} }),
    };
  }

  for (const m of html.matchAll(/<([a-z0-9]+)[^>]*\bid=["']([^"']+)["']([^>]*)>/gi)) {
    const [, tag, id, rest] = m;
    const clsMatch = rest.match(/\bclass=["']([^"']*)["']/i);
    const valMatch = rest.match(/\bvalue=["']([^"']*)["']/i);
    elements.set(id, makeElement(id, tag, clsMatch ? clsMatch[1] : '', valMatch ? valMatch[1] : ''));
  }
  assert.ok(elements.has('deviceConnectModal'), 'deviceConnectModal missing');
  assert.ok(elements.has('connectGuideSteps'), 'connectGuideSteps missing');
  assert.ok(elements.get('toastBanner').classList.contains('pointer-events-none'), 'toastBanner must have pointer-events-none');

  const store = new Map([
    ['studysense_clean_v3', 'true'],
    ['studysense_profiles', JSON.stringify([{ id: 99, name: 'CachedOld', studyMins: 25, breakMins: 5, minDist: 30 }])],
    ['studysense_esp_ip', '192.168.1.100'],
    ['studysense_user_id', 'user_old123'],
  ]);

  const espNvs = {
    appConnected: false,
    flicker3xTriggered: 0,
    buzzer1sRung: 0,
    activeProfile: 0,
    autoMode: true,
    slots: [
      { configured: false, name: '', studyM: 25, breakM: 5, minCm: 30, postureAlert: true, buzzer: true, led: true, studiedM: 0 },
      { configured: false, name: '', studyM: 25, breakM: 5, minCm: 30, postureAlert: true, buzzer: true, led: true, studiedM: 0 },
      { configured: false, name: '', studyM: 25, breakM: 5, minCm: 30, postureAlert: true, buzzer: true, led: true, studiedM: 0 },
    ],
  };

  function makeEspStatus() {
    const count = espNvs.slots.filter((s) => s.configured).length;
    const ap = espNvs.slots[espNvs.activeProfile];
    return {
      appConnected: espNvs.appConnected,
      profileCount: count,
      activeProfile: espNvs.activeProfile,
      autoMode: espNvs.autoMode,
      stateStr: 'STANDBY',
      timerMode: 'study',
      timerRunning: false,
      remainingSecs: ap.studyM * 60,
      totalSecs: ap.studyM * 60,
      distanceCm: 45,
      studentPresent: true,
      pirPresent: true,
      ledGreen: false,
      ledBlue: true,
      ledRed: false,
      buzzerActive: false,
      studentName: ap.configured ? ap.name : '',
      studiedMinsToday: ap.studiedM,
      profiles: espNvs.slots.map((s, idx) => ({ idx, ...s })),
    };
  }

  let wifiBindCalls = 0;
  let wifiUnbindCalls = 0;
  const wifiOps = [];
  const fetchCalls = [];
  const intervals = new Map();
  let nextIntervalId = 1;
  const clearedIntervals = [];

  let mockCloudRecord = null;

  const mockWindow = {
    location: { protocol: 'http:', hostname: 'localhost' },
    localStorage: {
      getItem: (k) => (store.has(k) ? store.get(k) : null),
      setItem: (k, v) => store.set(k, String(v)),
      removeItem: (k) => store.delete(k),
    },
    navigator: {
      userAgent: 'StudySenseAndroid',
    },
    StudySenseNative: {
      isBleSupported: () => true,
      bleConnect: () => { mockWindow._bleConnectCalled = (mockWindow._bleConnectCalled || 0) + 1; },
      bleDisconnect: () => { mockWindow._bleDisconnected = true; },
      bleWrite: (cmd) => { (mockWindow._bleWrites ||= []).push(cmd); },
      isBleConnected: () => Boolean(mockWindow._bleConnectedFlag),
      bindStudyWifi: () => { wifiBindCalls++; wifiOps.push('bind'); return true; },
      unbindStudyWifi: () => { wifiUnbindCalls++; wifiOps.push('unbind'); },
    },
    document: {
      readyState: 'complete',
      getElementById: (id) => elements.get(id) || null,
      addEventListener: () => {},
    },
    fetch: async (url, opts = {}) => {
      fetchCalls.push({ url, method: opts.method || 'GET', body: opts.body || '' });
      if (url.startsWith('http://') && url.endsWith('/connect')) {
        if (!espNvs.appConnected) espNvs.flicker3xTriggered++;
        espNvs.appConnected = true;
        return { ok: true, status: 200, json: async () => makeEspStatus() };
      }
      if (url.startsWith('http://') && url.endsWith('/status')) {
        return { ok: true, status: 200, json: async () => makeEspStatus() };
      }
      if (url.startsWith('http://') && url.includes('/config')) {
        const u = new URL(url);
        const qIdx = u.searchParams.get('profileIdx');
        if (opts.body) {
          const body = JSON.parse(opts.body);
          const slot = Number.isInteger(body.profileIdx) ? body.profileIdx : (qIdx !== null ? Number(qIdx) : espNvs.activeProfile);
          espNvs.activeProfile = slot;
          espNvs.slots[slot] = {
            configured: true,
            name: body.studentName,
            studyM: body.studyDurationMins ?? 25,
            breakM: body.breakDurationMins ?? 5,
            minCm: body.minPostureDistCm ?? 30,
            postureAlert: body.postureAlertEnabled ?? true,
            buzzer: body.buzzerEnabled ?? true,
            led: body.ledEnabled ?? true,
            studiedM: 0,
          };
        } else if (qIdx !== null) {
          espNvs.activeProfile = Number(qIdx);
        }
        espNvs.buzzer1sRung++;
        return { ok: true, status: 200, json: async () => makeEspStatus() };
      }
      if (url.startsWith('http://') && url.includes('/profile/delete')) {
        const u = new URL(url);
        const slot = Number(u.searchParams.get('profileIdx') ?? 0);
        espNvs.slots[slot] = { configured: false, name: '', studyM: 25, breakM: 5, minCm: 30, postureAlert: true, buzzer: true, led: true, studiedM: 0 };
        espNvs.buzzer1sRung++;
        return { ok: true, status: 200, json: async () => makeEspStatus() };
      }
      if (url.startsWith('http://') && (url.endsWith('/timer') || url.endsWith('/manual') || url.endsWith('/disconnect'))) {
        return { ok: true, status: 200, json: async () => makeEspStatus() };
      }
      if (url.startsWith('/api/sync')) {
        if ((opts.method || 'GET').toUpperCase() === 'POST') {
          mockCloudRecord = JSON.parse(opts.body);
          return { ok: true, status: 200, json: async () => ({ success: true, data: mockCloudRecord }) };
        }
        return {
          ok: true,
          status: 200,
          json: async () => ({
            success: true,
            exists: Boolean(mockCloudRecord),
            data: mockCloudRecord,
          }),
        };
      }
      if (url.startsWith('/version.json')) {
        return { ok: true, status: 200, json: async () => ({ versionCode: 4, versionName: '1.2.3' }) };
      }
      throw new Error('Unexpected fetch: ' + url);
    },
    AbortController: globalThis.AbortController,
    TextEncoder: globalThis.TextEncoder,
    TextDecoder: globalThis.TextDecoder,
    URL: globalThis.URL,
    setTimeout: () => 1,
    clearTimeout: () => {},
    setInterval: (fn, ms) => {
      const id = nextIntervalId++;
      intervals.set(id, { fn, ms });
      return id;
    },
    clearInterval: (id) => {
      if (id !== undefined && id !== null) {
        clearedIntervals.push(id);
        intervals.delete(id);
      }
    },
    console,
  };
  mockWindow.window = mockWindow;
  Object.assign(mockWindow, {
    localStorage: mockWindow.localStorage,
    navigator: mockWindow.navigator,
    document: mockWindow.document,
    location: mockWindow.location,
    fetch: mockWindow.fetch,
    setInterval: mockWindow.setInterval,
    clearInterval: mockWindow.clearInterval,
  });

  vm.runInNewContext(jsCode, mockWindow);

  // 1. Initial state before connect: legacy IP migrated -> 192.168.4.1, gate open, zero cached profile leaked
  assert.equal(elements.get('espIpInput').value, '192.168.4.1');
  assert.equal(elements.get('deviceConnectModal').classList.contains('hidden'), false, 'Gate modal must be shown initially');
  assert.equal(elements.get('activeName').innerText, 'Device Not Connected', 'Profiles must NOT load before connection');
  assert.equal(elements.get('profilesGrid').innerHTML.includes('CachedOld'), false, 'Cached localStorage profile must remain hidden before ESP32 link');

  // 2. Guided steps reveal
  mockWindow.showConnectGuidedSteps();
  assert.equal(elements.get('connectGuideSteps').classList.contains('hidden'), false, 'Guided steps must reveal cleanly');

  // 3. Connect ESP32 HTTP when 0 profiles stored -> gate hides, Wi-Fi bound, FTUX modal pops up
  const ok0 = await mockWindow.connectESP32FromGate(false);
  assert.equal(ok0, true);
  assert.ok(wifiBindCalls >= 1, 'Android bindStudyWifi should run');
  assert.equal(espNvs.flicker3xTriggered, 1, 'Connection triggers ESP32 3x flicker');
  assert.equal(elements.get('deviceConnectModal').classList.contains('hidden'), true, 'Gate dismisses once ESP32 connected');
  assert.equal(elements.get('firstTimeSetupModal').classList.contains('hidden'), false, 'Empty ESP32 triggers FTUX profile creation modal');

  // 4. Create first profile via FTUX -> syncs to ESP32 NVS slot 0 & rings buzzer, and syncToCloud restores bindStudyWifi!
  elements.get('setupNameInput').value = 'Bhavya';
  elements.get('setupStudyMins').value = '30';
  elements.get('setupBreakMins').value = '5';
  elements.get('setupMinDist').value = '35';
  const opsLenBeforeFtuxSync = wifiOps.length;
  await mockWindow.finishFirstTimeSetup();
  assert.equal(espNvs.slots[0].configured, true);
  assert.equal(espNvs.slots[0].name, 'Bhavya');
  assert.equal(espNvs.buzzer1sRung, 1, 'Profile creation rings ESP32 buzzer');
  assert.equal(elements.get('activeName').innerText, 'Bhavya');
  assert.equal(wifiOps.at(-1), 'bind', 'syncToCloud during HTTP session must restore bindStudyWifi in finally');
  assert.ok(wifiOps.slice(opsLenBeforeFtuxSync).includes('unbind'), 'syncToCloud must unbind before cloud fetch');

  // 5. SoftAP HTTP callers bind StudyWifi before fetching + polling interval triggers bindStudyWifi
  const bindsBeforeHttpOps = wifiBindCalls;
  await mockWindow.sendTimerActionToESP32('start');
  assert.ok(wifiBindCalls > bindsBeforeHttpOps, 'sendTimerActionToESP32 must ensure SoftAP Wi-Fi binding');
  const bindsBeforeManual = wifiBindCalls;
  mockWindow.manualHardwareToggle('green');
  assert.ok(wifiBindCalls > bindsBeforeManual, 'sendManualPayload must ensure SoftAP Wi-Fi binding');
  mockWindow.toggleOperatingMode(); // return to autoMode

  const pollEntry = [...intervals.values()].find((v) => v.ms === 1500);
  assert.ok(pollEntry, 'ESP32 1500ms polling interval must be registered');
  const bindsBeforePoll = wifiBindCalls;
  await pollEntry.fn();
  assert.ok(wifiBindCalls > bindsBeforePoll, 'startPollingESP32 tick must ensure SoftAP Wi-Fi binding');

  // 6. Check updates restores bindStudyWifi in finally when espTransport === 'http'
  const opsLenBeforeUpdate = wifiOps.length;
  await mockWindow.checkAppUpdates();
  assert.ok(wifiOps.slice(opsLenBeforeUpdate).includes('unbind'), 'checkAppUpdates must unbind SoftAP');
  assert.equal(wifiOps.at(-1), 'bind', 'checkAppUpdates must restore bindStudyWifi in finally');

  // 7. Live ESP32 away-label preservation in applyLiveESP32State()
  mockWindow.applyLiveESP32State({
    stateStr: 'STUDYING',
    timerRunning: true,
    autoMode: true,
    pirPresent: false,
    studentPresent: false,
    absenceWarning: true,
    continuousAlarm: false,
    distanceCm: 45,
  });
  assert.equal(elements.get('timerStatusLabel').innerText, 'STUDENT AWAY (PAUSED)', 'Must preserve STUDENT AWAY (PAUSED) when absenceWarning / away');

  mockWindow.applyLiveESP32State({
    stateStr: 'STUDYING',
    timerRunning: true,
    autoMode: true,
    pirPresent: false,
    studentPresent: false,
    absenceWarning: false,
    continuousAlarm: true,
    distanceCm: 45,
  });
  assert.equal(elements.get('timerStatusLabel').innerText, 'ALERT ACTIVE', 'Must show ALERT ACTIVE during continuousAlarm');

  mockWindow.applyLiveESP32State({
    stateStr: 'STUDYING',
    timerRunning: true,
    autoMode: true,
    pirPresent: true,
    studentPresent: true,
    absenceWarning: false,
    continuousAlarm: false,
    distanceCm: 45,
  });
  assert.equal(elements.get('timerStatusLabel').innerText, 'FOCUSING', 'Must show FOCUSING when present');

  // 8. PIR Away -> Return status label local simulator check
  await mockWindow.setTimerMode('study');
  await mockWindow.startTimer();
  mockWindow.toggleSimPresence(false);
  mockWindow.timerTick();
  assert.equal(elements.get('timerStatusLabel').innerText, 'STUDENT AWAY (PAUSED)');
  mockWindow.toggleSimPresence(true);
  mockWindow.timerTick();
  assert.equal(elements.get('timerStatusLabel').innerText, 'FOCUSING', 'Must restore FOCUSING when PIR returns');

  // 9. Multi-profile restoreFromCloud() pushes all restored profiles (up to 3 slots) and restores bindStudyWifi
  mockCloudRecord = {
    activeProfileId: 100,
    profiles: [
      { id: 100, espSlot: 0, name: 'Bhavya', studyMins: 30, breakMins: 5, minDist: 35, postureAlert: true, buzzer: true, led: true, todayStudied: 12 },
      { id: 101, espSlot: 1, name: 'Krishna', studyMins: 45, breakMins: 10, minDist: 30, postureAlert: true, buzzer: true, led: true, todayStudied: 20 },
      { id: 102, espSlot: 2, name: 'Ananya', studyMins: 50, breakMins: 10, minDist: 32, postureAlert: true, buzzer: true, led: true, todayStudied: 5 },
    ],
  };
  const opsLenBeforeRestore = wifiOps.length;
  const restoredOk = await mockWindow.restoreFromCloud('multi_slot_test');
  assert.equal(restoredOk, true);
  assert.ok(wifiOps.slice(opsLenBeforeRestore).includes('unbind'), 'restoreFromCloud must unbind for cloud GET');
  assert.equal(wifiOps.at(-1), 'bind', 'restoreFromCloud must restore bindStudyWifi after GET and ESP32 push');
  assert.equal(espNvs.slots[0].name, 'Bhavya');
  assert.equal(espNvs.slots[1].name, 'Krishna');
  assert.equal(espNvs.slots[2].name, 'Ananya');
  assert.equal(espNvs.activeProfile, 0, 'Active profile must remain active on ESP32 after multi-profile restore');

  // 10. Clean reset stops active ESP32 poll interval before resetting IP
  elements.get('espIpInput').value = '192.168.50.10';
  mockWindow.askConfirm = async () => true;
  const pollCountBeforeReset = intervals.size;
  assert.ok(pollCountBeforeReset >= 1, 'Expected active poll interval before reset');
  await mockWindow.resetToFirstTimeSetup();
  assert.equal(intervals.size, 0, 'resetToFirstTimeSetup must clear active ESP32 poll interval');
  assert.equal(elements.get('espIpInput').value, '192.168.4.1');

  // 11. Desktop Preview Mode sets #connText to "Simulator Mode"
  mockWindow.disconnectESP32(true);
  mockWindow.enterDesktopPreviewMode();
  assert.equal(elements.get('connText').innerText, 'Simulator Mode', 'enterDesktopPreviewMode must update #connText to Simulator Mode');

  // 12. Native Android BLE bridge path + BLE MANUAL:<target> toggle
  mockWindow.disconnectESP32(true);
  assert.equal(elements.get('deviceConnectModal').classList.contains('hidden'), false);
  assert.equal(elements.get('activeName').innerText, 'Device Not Connected');

  await mockWindow.connectBLE();
  assert.equal(mockWindow._bleConnectCalled, 1);
  mockWindow._bleConnectedFlag = true;
  mockWindow._onNativeBleState('connected', 'StudyMonitor');
  mockWindow._onNativeBleProfiles(JSON.stringify({
    active: 1,
    count: 2,
    c: 1,
    items: [
      { i: 0, n: 'Bhavya', s: 30, b: 5, cm: 35, pa: 1, bz: 1, ld: 1, st: 10 },
      { i: 1, n: 'Krishna', s: 45, b: 10, cm: 30, pa: 1, bz: 1, ld: 1, st: 20 },
    ],
  }));
  assert.equal(elements.get('firstTimeSetupModal').classList.contains('hidden'), true, 'FTUX must NOT pop up when ESP32 already stores profiles');
  assert.equal(elements.get('activeName').innerText, 'Krishna');
  assert.ok(elements.get('profilesGrid').innerHTML.includes('Bhavya'));
  assert.ok(elements.get('profilesGrid').innerHTML.includes('Krishna'));

  await mockWindow.selectProfile(100);
  assert.ok(mockWindow._bleWrites.some((w) => w === 'SET_PROF:0'), 'BLE profile switch writes SET_PROF:0');

  mockWindow._bleWrites = [];
  mockWindow.manualHardwareToggle('red');
  assert.ok(mockWindow._bleWrites.includes('MANUAL:red'), 'manualHardwareToggle must send MANUAL:red over BLE');
  mockWindow.manualHardwareToggle('buzzer');
  assert.ok(mockWindow._bleWrites.includes('MANUAL:buzzer'), 'manualHardwareToggle must send MANUAL:buzzer over BLE');

  const prevUnbind = wifiUnbindCalls;
  await mockWindow.syncToCloud(true);
  assert.ok(wifiUnbindCalls > prevUnbind, 'syncToCloud should unbind SoftAP Wi-Fi for internet access');

  // 13. Dashboard quick Focus/Break duration steppers, non-autostart Break switch, and Bluetooth-off disconnect guard
  // (Active profile from step 12 is Bhavya: studyMins=30, breakMins=5)
  mockWindow._bleWrites = [];
  await mockWindow.setTimerMode('study', false);
  mockWindow.adjustQuickDuration('study', 5);
  assert.equal(elements.get('quickFocusVal').innerText, '35m');
  assert.equal(elements.get('timerDisplay').innerText, '35:00');
  assert.equal(Number(elements.get('inputStudyDur').value), 35);
  await mockWindow.flushPendingDurationSync();
  assert.ok(mockWindow._bleWrites.some((w) => w.startsWith('CFG:') && w.includes('"s":35')), 'Quick focus duration change must sync s:35 over BLE');

  mockWindow._bleWrites = [];
  await mockWindow.setTimerMode('break', true);
  assert.equal(elements.get('timerBtnText').innerText, 'Start Break', 'Switching to Break mode must stay standby/paused');
  assert.equal(elements.get('timerStatusLabel').innerText, 'REST & RECHARGE');
  assert.equal(elements.get('timerDisplay').innerText, '05:00');
  assert.ok(mockWindow._bleWrites.includes('MODE_BREAK'), 'Switching to Break mode sends MODE_BREAK');

  mockWindow._bleWrites = [];
  mockWindow.adjustQuickDuration('break', 5);
  assert.equal(elements.get('quickBreakVal').innerText, '10m');
  assert.equal(elements.get('timerDisplay').innerText, '10:00');
  assert.equal(Number(elements.get('inputBreakDur').value), 10);
  await mockWindow.flushPendingDurationSync();
  assert.ok(mockWindow._bleWrites.some((w) => w.startsWith('CFG:') && w.includes('"b":10')), 'Quick break duration change must sync b:10 over BLE');

  mockWindow.startTimer();
  assert.equal(elements.get('timerBtnText').innerText, 'Pause Break');
  mockWindow._bleConnectedFlag = false;
  mockWindow._onNativeBleState('disconnected', 'Bluetooth turned off');
  assert.equal(elements.get('deviceConnectModal').classList.contains('hidden'), false, 'Bluetooth off must re-open connection gate');
  assert.equal(elements.get('activeName').innerText, 'Device Not Connected');
  assert.equal(elements.get('timerDisplay').innerText, '--:--');
  assert.equal(elements.get('quickFocusVal').innerText, '--m');
  assert.equal(elements.get('quickBreakVal').innerText, '--m');
  assert.equal(elements.get('connectGateHeading').innerText, 'No device connected');
  assert.ok(elements.get('connectGateBadgeText').innerText.includes('Bluetooth turned off'), 'Gate badge must report Bluetooth turned off');

  // Reconnect & confirm stale BLE flag check on toggleTimer immediately disconnects if radio dropped
  mockWindow._bleConnectedFlag = true;
  mockWindow._onNativeBleState('connected', 'StudyMonitor');
  mockWindow._bleConnectedFlag = false;
  mockWindow.toggleTimer();
  assert.equal(elements.get('deviceConnectModal').classList.contains('hidden'), false, 'toggleTimer must block & lock if BLE hardware link dropped');

  // 14. api/sync.js espSlot sanitization & round-trip test
  const syncMod = await import(pathToFileURL(path.join(REPO_ROOT, 'api', 'sync.js')).href);
  const handler = syncMod.default;
  async function invokeSync(method, userId, bodyObj = null) {
    let statusCode = 200;
    let rawOut = '';
    const res = {
      status(code) { statusCode = code; return this; },
      set statusCode(code) { statusCode = code; },
      get statusCode() { return statusCode; },
      setHeader() {},
      end(chunk) { rawOut += chunk || ''; },
    };
    const req = {
      method,
      url: `/api/sync?userId=${encodeURIComponent(userId)}`,
      headers: { 'x-user-id': userId },
      query: { userId },
      body: bodyObj,
    };
    await handler(req, res);
    return { statusCode, json: rawOut ? JSON.parse(rawOut) : null };
  }
  const testUid = `vm_sync_${Date.now()}`;
  const postRes = await invokeSync('POST', testUid, {
    device: 'Web',
    activeProfileId: 101,
    profiles: [
      { id: 100, espSlot: 0, name: 'SlotZero', studyMins: 25, breakMins: 5, minDist: 30 },
      { id: 101, espSlot: 2, name: 'SlotTwo', studyMins: 40, breakMins: 10, minDist: 35 },
      { id: 102, espSlot: 9, name: 'InvalidSlot', studyMins: 25, breakMins: 5, minDist: 30 },
    ],
  });
  assert.equal(postRes.statusCode, 200);
  assert.equal(postRes.json.data.profiles[0].espSlot, 0);
  assert.equal(postRes.json.data.profiles[1].espSlot, 2);
  assert.equal('espSlot' in postRes.json.data.profiles[2], false, 'Invalid espSlot must be stripped');
  const getRes = await invokeSync('GET', testUid);
  assert.equal(getRes.statusCode, 200);
  assert.equal(getRes.json.exists, true);
  assert.equal(getRes.json.data.profiles[1].espSlot, 2);
  const delRes = await invokeSync('DELETE', testUid);
  assert.equal(delRes.statusCode, 200);
  assert.equal(delRes.json.deleted, true);

  console.log('ALL 14 NODE VM & API/SYNC ASSERTIONS PASSED!');
}

function findChromeBinary() {
  const candidates = [
    process.env.CHROME_PATH,
    '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
    '/Applications/Chromium.app/Contents/MacOS/Chromium',
  ].filter(Boolean);
  for (const p of candidates) {
    if (fs.existsSync(p)) return p;
  }
  return null;
}

function startLocalStaticServer() {
  const mimeTypes = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'application/javascript; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.svg': 'image/svg+xml',
  };
  const server = http.createServer((req, res) => {
    const reqUrl = new URL(req.url || '/', 'http://127.0.0.1');
    if (reqUrl.pathname === '/api/sync') {
      res.setHeader('Content-Type', 'application/json; charset=utf-8');
      if (req.method === 'POST') {
        res.end(JSON.stringify({ success: true, message: 'Local test sync OK' }));
      } else {
        res.end(JSON.stringify({ success: true, exists: false, data: null }));
      }
      return;
    }
    let rel = reqUrl.pathname === '/' ? '/index.html' : reqUrl.pathname;
    const safePath = path.resolve(REPO_ROOT, '.' + rel);
    if (!safePath.startsWith(REPO_ROOT) || !fs.existsSync(safePath) || fs.statSync(safePath).isDirectory()) {
      res.statusCode = 404;
      res.end('Not found');
      return;
    }
    const ext = path.extname(safePath);
    res.setHeader('Content-Type', mimeTypes[ext] || 'application/octet-stream');
    fs.createReadStream(safePath).pipe(res);
  });
  return new Promise((resolve) => {
    server.listen(0, '127.0.0.1', () => {
      const addr = server.address();
      resolve({ server, url: `http://127.0.0.1:${addr.port}/` });
    });
  });
}

async function runChromeCdpSuite(targetUrl) {
  const chromeBin = findChromeBinary();
  if (!chromeBin) {
    console.log('Chrome binary not found; skipping headless CDP browser checks.');
    return;
  }

  const tmpBase = process.env.STUDYSENSE_TMP_DIR || os.tmpdir();
  fs.mkdirSync(tmpBase, { recursive: true });
  const userDataDir = fs.mkdtempSync(path.join(tmpBase, 'studysense-cdp-'));

  const chromeProc = spawn(chromeBin, [
    '--headless=new',
    '--disable-gpu',
    '--no-first-run',
    '--no-default-browser-check',
    '--remote-debugging-port=0',
    `--user-data-dir=${userDataDir}`,
    'about:blank',
  ], { stdio: ['ignore', 'pipe', 'pipe'] });

  let wsUrl = null;
  try {
    wsUrl = await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error('Chrome DevTools startup timeout')), 15000);
      let stderrBuf = '';
      chromeProc.stderr.on('data', (chunk) => {
        stderrBuf += chunk.toString();
        const m = stderrBuf.match(/DevTools listening on (ws:\/\/[^\s]+)/);
        if (m) {
          clearTimeout(timer);
          resolve(m[1]);
        }
      });
      chromeProc.on('exit', (code) => {
        clearTimeout(timer);
        reject(new Error(`Chrome exited early (${code}): ${stderrBuf}`));
      });
    });

    const targetsRes = await fetch(wsUrl.replace(/^ws:/, 'http:').replace(/\/devtools\/browser\/.*$/, '/json/list'));
    const targets = await targetsRes.json();
    const pageTarget = targets.find((t) => t.type === 'page') || targets[0];
    assert.ok(pageTarget && pageTarget.webSocketDebuggerUrl, 'No CDP page target found');

    const ws = new WebSocket(pageTarget.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
      ws.addEventListener('open', resolve, { once: true });
      ws.addEventListener('error', reject, { once: true });
    });

    let msgId = 1;
    const pending = new Map();
    const requestUrls = new Map();
    const consoleErrors = [];
    const pageErrors = [];
    const failedRequests = [];
    const httpErrors = [];
    const isLocalHttp = targetUrl.startsWith('http://127.0.0.1');

    ws.addEventListener('message', (ev) => {
      const msg = JSON.parse(ev.data);
      if (msg.id && pending.has(msg.id)) {
        const { resolve, reject } = pending.get(msg.id);
        pending.delete(msg.id);
        if (msg.error) reject(new Error(msg.error.message));
        else resolve(msg.result);
        return;
      }
      if (msg.method === 'Network.requestWillBeSent') {
        requestUrls.set(msg.params.requestId, msg.params.request?.url || '');
      } else if (msg.method === 'Network.responseReceived') {
        const status = msg.params?.response?.status || 0;
        const url = msg.params?.response?.url || '';
        if (status >= 400 && !url.endsWith('/favicon.ico')) {
          httpErrors.push(`${status} ${url}`);
        }
      } else if (msg.method === 'Runtime.consoleAPICalled' && msg.params?.type === 'error') {
        consoleErrors.push(JSON.stringify(msg.params.args));
      } else if (msg.method === 'Runtime.exceptionThrown') {
        pageErrors.push(JSON.stringify(msg.params.exceptionDetails));
      } else if (msg.method === 'Network.loadingFailed' && !msg.params?.canceled) {
        const url = requestUrls.get(msg.params.requestId) || '';
        if (isLocalHttp && url.startsWith('http://192.168.4.1/')) return;
        failedRequests.push(`${msg.params?.errorText || 'loadingFailed'} (${url})`);
      }
    });

    function cdp(method, params = {}) {
      const id = msgId++;
      return new Promise((resolve, reject) => {
        pending.set(id, { resolve, reject });
        ws.send(JSON.stringify({ id, method, params }));
      });
    }

    async function evalJs(expr) {
      const r = await cdp('Runtime.evaluate', {
        expression: expr,
        returnByValue: true,
        awaitPromise: true,
      });
      if (r.exceptionDetails) {
        throw new Error(`Page eval error: ${JSON.stringify(r.exceptionDetails)}`);
      }
      return r.result?.value;
    }

    async function waitForReady(timeoutMs = 15000) {
      const deadline = Date.now() + timeoutMs;
      while (Date.now() < deadline) {
        const ready = await evalJs(`Boolean(document.getElementById('deviceConnectModal') && document.getElementById('activeName') && document.getElementById('connText') && typeof enterDesktopPreviewMode === 'function')`);
        if (ready) return;
        await new Promise((r) => setTimeout(r, 150));
      }
      throw new Error('Timed out waiting for StudySense DOM & scripts to load');
    }

    await cdp('Page.enable');
    await cdp('Runtime.enable');
    await cdp('Network.enable');

    // Desktop 1280x800 test
    await cdp('Emulation.setDeviceMetricsOverride', {
      width: 1280,
      height: 800,
      deviceScaleFactor: 1,
      mobile: false,
    });
    await cdp('Page.navigate', { url: targetUrl });
    await waitForReady();

    const desktopGate = await evalJs(`(() => ({
      title: document.title,
      gateVisible: !document.getElementById('deviceConnectModal').classList.contains('hidden'),
      activeName: document.getElementById('activeName').innerText,
      connText: document.getElementById('connText').innerText,
      scrollWidth: document.documentElement.scrollWidth,
      innerWidth: window.innerWidth,
      pcSimDisplay: getComputedStyle(document.getElementById('pcSimulator')).display,
      previewWrapDisplay: getComputedStyle(document.getElementById('desktopPreviewWrap')).display
    }))()`);
    assert.equal(desktopGate.gateVisible, true, 'Desktop gate must start visible');
    assert.equal(desktopGate.activeName, 'Device Not Connected');
    assert.equal(desktopGate.connText, 'Not Connected');
    assert.ok(desktopGate.scrollWidth <= desktopGate.innerWidth, 'Desktop must have zero horizontal overflow');
    assert.equal(desktopGate.pcSimDisplay, 'flex');

    await evalJs(`document.getElementById('desktopPreviewBtn').click()`);
    await new Promise((r) => setTimeout(r, 250));
    const afterPreview = await evalJs(`(() => ({
      gateHidden: document.getElementById('deviceConnectModal').classList.contains('hidden'),
      ftuxVisible: !document.getElementById('firstTimeSetupModal').classList.contains('hidden'),
      connText: document.getElementById('connText').innerText
    }))()`);
    assert.equal(afterPreview.gateHidden, true);
    assert.equal(afterPreview.ftuxVisible, true);
    assert.equal(afterPreview.connText, 'Simulator Mode', 'Desktop Preview must show Simulator Mode in #connText');

    await evalJs(`(() => {
      document.getElementById('setupNameInput').value = 'BrowserProbe';
      finishFirstTimeSetup();
    })()`);
    await new Promise((r) => setTimeout(r, 250));
    const afterFtux = await evalJs(`(() => ({
      ftuxHidden: document.getElementById('firstTimeSetupModal').classList.contains('hidden'),
      activeName: document.getElementById('activeName').innerText,
      timerDisplay: document.getElementById('timerDisplay').innerText,
      timerStatusLabel: document.getElementById('timerStatusLabel').innerText
    }))()`);
    assert.equal(afterFtux.ftuxHidden, true);
    assert.equal(afterFtux.activeName, 'BrowserProbe');
    assert.equal(afterFtux.timerDisplay, '25:00');

    await evalJs(`(() => {
      document.getElementById('quickFocusIncBtn').click();
      document.getElementById('quickBreakIncBtn').click();
    })()`);
    await new Promise((r) => setTimeout(r, 100));
    const afterQuickDur = await evalJs(`(() => ({
      quickFocusVal: document.getElementById('quickFocusVal').innerText,
      quickBreakVal: document.getElementById('quickBreakVal').innerText,
      timerDisplay: document.getElementById('timerDisplay').innerText,
      inputStudyDur: document.getElementById('inputStudyDur').value,
      inputBreakDur: document.getElementById('inputBreakDur').value
    }))()`);
    assert.equal(afterQuickDur.quickFocusVal, '30m');
    assert.equal(afterQuickDur.quickBreakVal, '6m');
    assert.equal(afterQuickDur.timerDisplay, '30:00');
    assert.equal(afterQuickDur.inputStudyDur, '30');
    assert.equal(afterQuickDur.inputBreakDur, '6');

    await evalJs(`document.getElementById('modeBreakBtn').click()`);
    await new Promise((r) => setTimeout(r, 100));
    const afterBreakSwitch = await evalJs(`(() => ({
      timerDisplay: document.getElementById('timerDisplay').innerText,
      timerStatusLabel: document.getElementById('timerStatusLabel').innerText,
      timerBtnText: document.getElementById('timerBtnText').innerText
    }))()`);
    assert.equal(afterBreakSwitch.timerDisplay, '06:00');
    assert.equal(afterBreakSwitch.timerStatusLabel, 'REST & RECHARGE');
    assert.equal(afterBreakSwitch.timerBtnText, 'Start Break');

    // Mobile 390x844 test (fresh localStorage)
    await evalJs(`localStorage.clear()`);
    await cdp('Emulation.setDeviceMetricsOverride', {
      width: 390,
      height: 844,
      deviceScaleFactor: 3,
      mobile: true,
    });
    await cdp('Page.navigate', { url: targetUrl });
    await waitForReady();

    const mobileState = await evalJs(`(() => ({
      gateVisible: !document.getElementById('deviceConnectModal').classList.contains('hidden'),
      scrollWidth: document.documentElement.scrollWidth,
      innerWidth: window.innerWidth,
      pcSimDisplay: getComputedStyle(document.getElementById('pcSimulator')).display,
      previewWrapDisplay: getComputedStyle(document.getElementById('desktopPreviewWrap')).display
    }))()`);
    assert.equal(mobileState.gateVisible, true);
    assert.ok(mobileState.scrollWidth <= mobileState.innerWidth, 'Mobile must have zero horizontal overflow');
    assert.equal(mobileState.pcSimDisplay, 'none');
    assert.equal(mobileState.previewWrapDisplay, 'none');

    // Also verify mobile connected Dashboard layout fits cleanly above bottomNavBar
    await evalJs(`(() => {
      window._onNativeBleState('connected', 'StudyMonitor');
      window._onNativeBleProfiles(JSON.stringify({
        active: 0, count: 1, c: 1,
        items: [{ i: 0, n: 'Krishna', s: 25, b: 5, cm: 30, pa: 1, bz: 1, ld: 1, st: 15 }]
      }));
    })()`);
    await new Promise((r) => setTimeout(r, 150));
    const mobileDash = await evalJs(`(() => {
      const nav = document.getElementById('bottomNavBar').getBoundingClientRect();
      const home = document.getElementById('tab-home').getBoundingClientRect();
      const main = document.getElementById('mainScrollContainer');
      const quickRow = document.getElementById('quickFocusWell').getBoundingClientRect();
      const quickBreak = document.getElementById('quickBreakWell').getBoundingClientRect();
      return {
        scrollWidth: document.documentElement.scrollWidth,
        innerWidth: window.innerWidth,
        navTop: nav.top,
        homeBottom: home.bottom,
        mainScrollHeight: main.scrollHeight,
        mainClientHeight: main.clientHeight,
        quickHeight: quickRow.height,
        quickGap: quickBreak.left - quickRow.right
      };
    })()`);
    assert.ok(mobileDash.scrollWidth <= mobileDash.innerWidth, 'Mobile connected dashboard must have zero horizontal overflow');
    assert.ok(mobileDash.quickHeight >= 32, 'Quick duration row must render');
    assert.ok(mobileDash.quickGap >= 6, 'Quick Focus & Break pills must not overlap');
    assert.ok(mobileDash.homeBottom <= mobileDash.navTop + 4, `Mobile #tab-home bottom (${mobileDash.homeBottom}) must fit above #bottomNavBar top (${mobileDash.navTop})`);

    assert.deepEqual(consoleErrors, [], `Console errors: ${consoleErrors.join('; ')}`);
    assert.deepEqual(pageErrors, [], `Page errors: ${pageErrors.join('; ')}`);
    assert.deepEqual(failedRequests, [], `Failed requests: ${failedRequests.join('; ')}`);
    assert.deepEqual(httpErrors, [], `HTTP errors: ${httpErrors.join('; ')}`);
    ws.close();
    console.log(`CHROME CDP DESKTOP (1280x800) & MOBILE (390x844) CHECKS PASSED for ${targetUrl}`);
  } finally {
    try { chromeProc.kill('SIGKILL'); } catch {}
    try { fs.rmSync(userDataDir, { recursive: true, force: true }); } catch {}
  }
}

async function main() {
  const args = process.argv.slice(2);
  const vmOnly = args.includes('--vm-only');
  const urlArg = args.find((a) => a.startsWith('--url='))?.slice('--url='.length);

  await runNodeVmAndApiAssertions();

  if (!vmOnly) {
    if (urlArg) {
      await runChromeCdpSuite(urlArg);
    } else {
      const { server, url } = await startLocalStaticServer();
      try {
        await runChromeCdpSuite(url);
      } finally {
        server.close();
      }
    }
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
