---
version: 2
slug: "index-html"
primary_target: "index.html"
related_targets:
  - "ios/Sources/App/ContentView.swift"
  - "ios/Sources/App/WebView.swift"
  - "ios/Sources/App/Info.plist"
  - "android/res/values/styles.xml"
  - "android/src/com/studysense/app/MainActivity.java"
  - "manifest.json"
  - "icon.svg"
---

# Surface Brief: index.html

- **Scope & Mode:** StudySense hardware controller web/PWA surface wrapped natively in iOS WKWebView and Android WebView (`Operate` mode).
- **Audience & Task:** Students sitting at a study desk pairing with their StudySense ESP32 stand over Bluetooth/Wi-Fi, tracking focus/break intervals, verifying straight-beam 5s-locked posture distance, toggling Rain Audio or hardware LEDs, and backing up profiles.

## Direction contract

- **THESIS:** Replace dark SaaS monochrome panels and legacy cyan/indigo icons with **Concept 1 — Braun Field Instrument**: tactile warm-stone instrument planes, monumental left-aligned tabular countdown + 28-tick vernier progress bar, positive posture reinforcement, and progressive disclosure of technical JSON payloads.
- **OWN-WORLD:** Warm Stone paper (`#f3f0e8` with subtle `12px` dot field), `#faf8f3` cream instrument cards, `#eae5da` / `#e5e0d4` control wells, Carbon `#161615` ink, Braun Vermilion (`#e8562a` / `#d14217` CTA / `#b93b14` ink), and semantic high-contrast hardware status tokens (`#145536` Green 26, `#1b4394` Blue 25, `#991f22` Red 33, `#7a4307` Amber).
- **STORY:** A student pairs their stand smoothly, immediately reads `READY TO FOCUS` / `FOCUSING` and `Optimal Posture` on calm paper surfaces, watches the 28-tick vermilion meter track every minute, and receives unmistakable red alerts only when slouching or stepping away past 5 seconds.
- **FIRST VIEWPORT:** Slim `#faf8f3` top header (`StudySense · IDEA Lab`, `AUTO`, connection badge), `#ebe6db` active student + `● LED` status strip, `Study Mode / Break Mode` toggle well, monumental `3.25rem` left-aligned countdown + 28-tick bar + thumb-zone `[↺] [Start Focus] [Audio]` action bar, linear Desk Calibration Ruler (`10–100cm`) with ruled 3-cell footer (`Studied today`, `Presence`, `Rain audio`), discrete 4-pin hardware strip (`Green 26`, `Blue 25`, `Red 33`, `Buzzer 23`), and fixed 4-tab dock.
- **FORM:** User-selected Concept 1 (`Braun Field Instrument`), executed code-first across Web, iOS (`UIStatusBarStyleDarkContent`), Android (`windowLightStatusBar`), and desktop `pcSimulator`.
- **FINISH:** Verified via `impeccable detect --json index.html`, `node scripts/verify_studysense.mjs` (13 VM tests + Chrome CDP checks), multi-screen PNG visual inspection, native iOS/Android builds, Vercel deployment, iPhone USB install, and GitHub release.
