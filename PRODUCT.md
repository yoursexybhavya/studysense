# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

## Users

Students and self-learners working at a physical study desk with the StudySense ESP32 hardware monitor, using their phone (iOS or Android companion app) or desktop browser (with the built-in PC Hardware Simulator) during focus and break sessions.

## Product Purpose

StudySense pairs a physical desk sensor stand (ESP32, HC-SR04 ultrasonic rangefinder, HC-SR501 PIR motion sensor, RGB status LEDs, buzzer, push button) with a companion controller app so students maintain healthy posture distance, track daily focus blocks, and pause or resume cleanly when they step away from their table.

## Positioning

Unlike generic software-only Pomodoro timers, StudySense enforces focus and ergonomics from real desk hardware: a 5-second session-startup distance calibration locks the student's baseline desk distance, triggers hardware Red LED and buzzer alerts if they slouch too close or stay away past 5 seconds, flickers Blue 3x on wireless link, and operates fully offline over BLE or ESP32 SoftAP (`192.168.4.1`) inside a native iOS/Android shell or PWA.

## Operating Context

- Used on desks under daytime study light or evening desk lamps alongside physical books, laptops, and a 3D-printed dual-tone (slate matte + warm orange accent ring) desk pod.
- Operated via phone apps (iOS `WKWebView` + CoreBluetooth, Android `WebView` + GATT), embedded ESP32 Wi-Fi AP (`192.168.4.1`), or Vercel-hosted PWA (`https://studysense-eight.vercel.app`) with offline fallback (zero external CDNs).
- Frequent quick interactions: checking countdown, reading locked constant desk distance, switching up to 3 hardware-stored student profiles, toggling Study/Break or Auto/Manual hardware outputs, and viewing posture/absence warnings immediately.

## Capabilities and Constraints

- Single self-contained offline UI (`index.html`, mirrored into `ios/Sources/Resources/www/index.html` and bundled into `StudySense.apk`), using inline CSS and inline SVG mask icons with zero external font/CDN network calls so SoftAP and offline WebViews load reliably.
- Preserves all DOM element IDs and JavaScript hooks required by iOS `BLEBridge.swift`, Android `StudySenseBleClient.java` / `MainActivity.java`, ESP32 JSON/BLE telemetry, and `scripts/verify_studysense.mjs` (Node VM + headless Chrome CDP assertions).
- Supports 4 primary views (`Dashboard`, `Profiles`, `Settings`, `ESP32 Link`), gate modals (`deviceConnectModal`, `firstTimeSetupModal`, `addProfileModal`, `confirmModal`), desktop side-by-side `pcSimulator`, and hardware LED mapping strictly tied to physical pins: Green = Active Study / Good Posture, Blue = Standby / Paused / Break, Red = Posture Slouch / Absence Alarm.

## Brand Commitments

- Name: **StudySense** (subtitle: `JIET IDEA Lab`).
- Physical hardware palette observed in the 3D-printed enclosure ([`render_v4_target_build_plate.png`](file:///Users/krishnajangid/Documents/Idea%20Lab/3d_model/render_v4_target_build_plate.png) & [`project_photos/`](file:///Users/krishnajangid/Documents/Idea%20Lab/project_photos/README.md)): charcoal matte body paired with a warm orange physical accent ring (`04_Accent_Ring_Orange.stl`) and discrete Green (`26`), Blue (`25`), Red (`33`) status LEDs.

## Evidence on Hand

- Live hardware implementation: `esp32/SmartStudyMonitor/SmartStudyMonitor.ino`, `index.html`, `ios/`, `android/`.
- Curated 3D build renders and hardware wiring photos in `3d_model/` and `project_photos/curated/`.
- No unverified user growth claims or third-party testimonials exist; UI telemetry displays live sensor values and session minutes stored locally or on ESP32 NVS.

## Product Principles

- Hardware truth first: on-screen LED indicators, connection status, and locked constant calibration distance always mirror actual ESP32 state without invented animations.
- Zero offline breakage: 100% self-contained assets that load instantaneously on airplane mode, SoftAP Wi-Fi, and WKWebView/Android WebView.
- Restraint in chrome, clarity in telemetry: quiet surfaces let countdown timing, posture distance, and real hardware LEDs carry visual weight.
