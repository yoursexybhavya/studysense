---
name: StudySense Design System
description: Matte Hardware Monograph design system anchored in the ESP32 3D-printed desk stand and warm anodized accents.
colors:
  bg-void: "#0e0f10"
  bg-shell: "#121315"
  bg-card: "#17181a"
  bg-raised: "#1f2124"
  bg-hover: "#27292d"
  surface-border: "#2c2f34"
  surface-track: "#2d3035"
  surface-dot-off: "#35383e"
  surface-pin-off: "#46494f"
  surface-ring-outline: "#52545b"
  surface-sensor-cap: "#e5e2da"
  text-primary: "#f3f1ec"
  text-secondary: "#b6b1a7"
  text-muted: "#938e85"
  accent: "#e8642c"
  accent-button: "#c24414"
  accent-button-hover: "#b03c10"
  accent-label: "#f28b5e"
  led-green: "#30b37b"
  led-green-text: "#75dfb0"
  led-blue: "#4f8cf6"
  led-blue-text: "#9cc0ff"
  led-red: "#e5484d"
  danger-button: "#b92b30"
  led-amber: "#d9822b"
  led-amber-text: "#f3cf9c"
  border-white-subtle: "rgba(255, 255, 255, 0.25)"
  shadow-dark: "rgba(0, 0, 0, 0.45)"
typography:
  display:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "2.75rem"
    fontWeight: 600
    lineHeight: 1
    letterSpacing: "-0.025em"
  heading:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "1.125rem"
    fontWeight: 600
    lineHeight: 1.3
    letterSpacing: "-0.015em"
  body:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "0.75rem"
    fontWeight: 400
    lineHeight: 1.5
    letterSpacing: "normal"
  label:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "0.6875rem"
    fontWeight: 500
    lineHeight: 1.25
    letterSpacing: "normal"
  mono:
    fontFamily: "ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace"
    fontSize: "0.75rem"
    fontWeight: 500
    lineHeight: 1.35
    letterSpacing: "normal"
rounded:
  xs: "3px"
  xxs: "4px"
  sm: "6px"
  ruler: "8px"
  md: "10px"
  lg: "12px"
  card: "14px"
  modal: "16px"
  panel: "24px"
  bezel: "32px"
  pill: "9999px"
spacing:
  xs: "6px"
  sm: "10px"
  md: "16px"
  lg: "20px"
  xl: "24px"
components:
  button-primary:
    backgroundColor: "{colors.text-primary}"
    textColor: "{colors.bg-void}"
    rounded: "{rounded.lg}"
    height: "48px"
  button-accent:
    backgroundColor: "{colors.accent-button}"
    textColor: "#ffffff"
    rounded: "{rounded.lg}"
    height: "44px"
  button-secondary:
    backgroundColor: "{colors.bg-raised}"
    textColor: "{colors.text-primary}"
    rounded: "{rounded.lg}"
    height: "44px"
  surface-card:
    backgroundColor: "{colors.bg-card}"
    textColor: "{colors.text-primary}"
    rounded: "{rounded.card}"
    padding: "16px"
---

## Overview

StudySense uses a **Matte Hardware Monograph** visual system derived directly from the physical 3D-printed ESP32 study stand (`3d_model/` slate body with the `04_Accent_Ring_Orange.stl` ring and discrete Green/Blue/Red GPIO status LEDs). The interface stays completely self-contained offline inside `index.html` across iOS (`WKWebView`), Android (`WebView`), ESP32 SoftAP (`192.168.4.1`), and PWA desktop/mobile shells.

## Colors

- **Matte Neutral Hierarchy**: Layered dark surfaces step gently (`#0e0f10` -> `#121315` -> `#17181a` -> `#1f2124` -> `#27292d`) separated by hairline `1px` warm borders (`rgba(243, 241, 236, 0.09)` and `rgba(243, 241, 236, 0.16)`).
- **Warm Ink**: Primary ink (`#f3f1ec`), secondary ink (`#b6b1a7`), and muted metadata (`#938e85`) avoid sterile blue-grey casts.
- **Terracotta Accent**: `#e8642c` anchors active nav indicators, focus timer ring progress, and baseline lock pins; `#c24414` provides >= 4.5:1 WCAG AA contrast for white-label BLE pairing CTAs (`#f28b5e` for dark-ground accent labels).
- **Hardware-Truth Semantics**: Green (`#30b37b`, GPIO 26), Blue (`#4f8cf6`, GPIO 25), Red (`#e5484d`, GPIO 33, with `#b92b30` solid alert surfaces for >= 4.5:1 contrast), and Amber (`#d9822b`) map strictly to physical ESP32 LEDs, PIR states, and 5-second calibration feedback.

## Typography

- Uses native platform system typography (`-apple-system`, `SF Pro Text`, `Segoe UI`, `system-ui`) so zero external font CDN calls are needed on SoftAP or offline WebViews.
- Focus countdown (`#timerDisplay`) renders at `3.25rem` (`font-weight: 600`, `tabular-nums`) inside a clean geometric stroke ring.
- Ultrasonic distances, countdown presets, pin labels, and scale ticks enforce `tabular-nums` alignment.
- All interactive UI text enforces an `11px` minimum floor and body copy stays `>= 12px`.

## Layout

- **Mobile (`< 768px`)**: Fullscreen edge-to-edge native shell (`100dvh`) matching iOS/Android safe-area insets (`--sat`, `--sab`, `#0e0f10` native backgrounds) with fixed top status bar, active student strip, scrollable tab content, and fixed 4-tab bottom navigation (`#bottomNavBar`).
- **Desktop (`>= 768px`)**: Centered two-column workspace framing the `412px` companion phone shell alongside the `430px` PC Hardware Simulator (`#pcSimulator`) showing physical GPIO 13/14 ultrasonic transducers, GPIO 27 PIR dome, and 3 discrete neck LEDs.

## Elevation & Depth

- Relies on tonal surface stepping and `1px` hairlines (`--hairline` / `--hairline-strong`) rather than frosted glass backdrop blurs or neon glows.
- Tactile press response uses crisp `150ms cubic-bezier(0.23, 1, 0.32, 1)` scale feedback (`0.975`) with zero continuous decorative `animate-pulse` or `animate-bounce` loops.

## Shapes

- Containers use subtle architectural radii (`6px` badges, `10px` inputs, `12px` controls, `14px` cards, `32px` desktop phone bezel).
- The calibration track (`#distanceRulerCard`) uses a flush horizontal bar (`28px` height, `8px` radius) separating slouch danger (`< minDist`), active safe zone, terracotta `lockedBaselineMarker`, and live sensor cursor.

## Components

- **Precision Timer Card**: Single-stroke SVG ring (`#timerRing`), proportional `tabular-nums` display, Study/Break segmented control, and off-white `Start Session` primary button (`#f3f1ec` on `#0e0f10`).
- **Desk Calibration Distance Ruler (`#distanceRulerCard`)**: Linear `10cm`–`160cm` scale rendering real-time HC-SR04 distance, slouch warning boundary (`< minDist`), 5-second calibration state, and locked baseline pin (`Lock XXcm`), paired with a ruled 3-cell telemetry footer (`Today`, `Presence`, `Focus audio`).
- **Bottom Toast Banner (`#toastBanner`)**: Appears cleanly above `#bottomNavBar` without obstructing the active student strip or top hardware status pills.

## Do's and Don'ts

- **Do** keep all styling, SVG masks, and scripts offline-contained inside `index.html` and mirrored via `ios/build-and-install.sh` and `android/build-apk.sh`.
- **Do** maintain exact DOM IDs (`#deviceConnectModal`, `#timerStatusLabel`, `#connText`, `#activeName`, `#distanceRulerCard`, `#pcSimulator`) required by native bridges and `scripts/verify_studysense.mjs`.
- **Don't** introduce purple/indigo/cyan AI gradients, frosted glass blur cards, decorative pulse animations, exclamation-mark toast/alert copy, or uncompiled Tailwind utility classes.
