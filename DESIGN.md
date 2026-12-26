---
name: StudySense Design System
description: Braun Field Instrument design system built on warm tactile stone surfaces, carbon controls, and calibrated vermilion accents.
colors:
  bg-void: "#dad5cb"
  bg-shell: "#f3f0e8"
  bg-card: "#faf8f3"
  bg-raised: "#eae5da"
  bg-track-well: "#e5e0d4"
  bg-hover: "#e1dbd0"
  bg-carbon: "#161615"
  bg-carbon-hover: "#2b2a27"
  text-white: "#ffffff"
  border-subtle-dark: "rgba(0, 0, 0, 0.08)"
  surface-ring-outline: "#52545b"
  surface-border: "#ddd7cb"
  surface-border-strong: "#cec7b9"
  surface-track: "#dbd5c7"
  surface-dot-off: "#c5beb0"
  surface-pin-off: "#9d9689"
  surface-strip: "#ebe6db"
  text-primary: "#161615"
  text-secondary: "#4e4b45"
  text-muted: "#6b665d"
  accent: "#e8562a"
  accent-cta: "#d14217"
  accent-cta-hover: "#bd3810"
  accent-ink: "#b93b14"
  accent-soft: "#faeae4"
  led-green: "#1f8a58"
  led-green-bg: "#dfefe6"
  led-green-border: "#207d52"
  led-green-ink: "#145536"
  led-blue: "#2e6be6"
  led-blue-bg: "#e1eaf9"
  led-blue-border: "#2b61cf"
  led-blue-ink: "#1b4394"
  led-red: "#c83e3e"
  led-red-bg: "#fce7e6"
  led-red-ink: "#991f22"
  danger-button: "#b92b30"
  led-amber: "#b96a12"
  led-amber-bg: "#fbf0dd"
  led-amber-border: "#c2761d"
  led-amber-ink: "#7a4307"
  toast-green: "#4cd395"
  toast-amber: "#f5b041"
  card-highlight: "#fffcf7"
typography:
  display:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "3.25rem"
    fontWeight: 700
    lineHeight: 0.96
    letterSpacing: "-0.04em"
  heading:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "1.125rem"
    fontWeight: 700
    lineHeight: 1.3
    letterSpacing: "-0.02em"
  body:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "0.75rem"
    fontWeight: 500
    lineHeight: 1.5
    letterSpacing: "normal"
  label:
    fontFamily: "-apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Segoe UI', system-ui, sans-serif"
    fontSize: "0.75rem"
    fontWeight: 600
    lineHeight: 1.25
    letterSpacing: "normal"
  mono:
    fontFamily: "ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace"
    fontSize: "0.75rem"
    fontWeight: 500
    lineHeight: 1.35
    letterSpacing: "normal"
rounded:
  tick: "1.5px"
  pin: "1px"
  xs: "3px"
  xxs: "0.25rem"
  sm: "6px"
  ruler: "7px"
  btn-sm: "0.5rem"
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
    backgroundColor: "{colors.bg-carbon}"
    textColor: "{colors.bg-shell}"
    rounded: "{rounded.md}"
    height: "44px"
  button-accent:
    backgroundColor: "{colors.accent-cta}"
    textColor: "#ffffff"
    rounded: "{rounded.md}"
    height: "44px"
  button-secondary:
    backgroundColor: "{colors.bg-raised}"
    textColor: "{colors.text-primary}"
    rounded: "{rounded.md}"
    height: "44px"
  surface-card:
    backgroundColor: "{colors.bg-card}"
    textColor: "{colors.text-primary}"
    rounded: "{rounded.card}"
    padding: "16px"
---

## Overview

StudySense uses the **Braun Field Instrument** visual system inspired by Dieter Rams desk chronometers and StudySense's physical 3D-printed hardware pod (`#161615` charcoal + `#e8562a` orange ring). All UI styles, SVG masks, and controller scripts run self-contained offline inside `index.html`, mirrored natively in iOS `WKWebView` and Android `WebView` (`v1.4.0`).

## Colors

- **Warm Stone Paper Ramp**: Tactile `#f3f0e8` dotted field ground paired with crisp `#faf8f3` instrument cards, `#ebe6db` student status strip, and `#eae5da` / `#e5e0d4` inset control wells.
- **Carbon Ink & Hairlines**: Primary ink `#161615`, secondary ink `#4e4b45`, muted metadata `#6b665d`, and subtle stone borders `#ddd7cb` / `#cec7b9`.
- **Braun Vermilion Accent**: `#e8562a` drives the vernier countdown ticks, active baseline lock marker, and brand status dot; `#d14217` provides >= 4.5:1 AA contrast for white-label buttons (`#b93b14` for light-ground links and active labels).
- **Hardware-Truth LED Semantics**: High-contrast pastel pill surfaces with dark accessible inks for Green 26 (`#dfefe6` / `#145536`), Blue 25 (`#e1eaf9` / `#1b4394`), Red 33 (`#fce7e6` / `#991f22`), and Amber (`#fbf0dd` / `#7a4307`).

## Typography

- Native platform sans stack (`-apple-system`, `SF Pro Text`, `Segoe UI`, `system-ui`) keeps offline SoftAP and WebView startup instant.
- Countdown timer `#timerDisplay` renders at `3.25rem` (`font-weight: 700`, `letter-spacing: -0.04em`, `tabular-nums`).
- Minimum body and telemetry copy stays `>= 12px` across mobile viewports.

## Signature Components

- **Braun 28-Tick Vernier Timer (`#timerTickBar`)**: Steps monotonically left-to-right during active focus/break sessions while keeping the hidden `#timerRing` state synchronized.
- **Desk Calibration Distance Ruler (`#distanceRulerCard`)**: Linear `10cm–100cm` slotted track with red slouch hazard (`< minDist`), green posture zone, vermilion `lockedBaselineMarker`, carbon caliper needle (`#liveDistanceCursor`), and a 3-cell daily telemetry footer (`Studied today`, `Presence`, `Rain audio`).
- **Tactile App Icon (`icon.svg`)**: Matte Warm Stone ground, calibrated Carbon lens ring, StudySense Vermilion aperture ring, and forest status pip.
