// Three operation modes (RDP absolute touch, TeamViewer relative touch, Desktop Native),
// dynamic pointer-type auto-detection, gesture preferences, clipboard privacy control,
// and customizable floating toolbar configuration.
//
// NOTE: Mode names describe UX ergonomics only. No proprietary RDP/TeamViewer protocols,
// code, or brand assets are used.

export const OPERATION_MODES = ['rdp', 'teamviewer', 'desktop'];
export const CLIPBOARD_POLICIES = ['bidirectional', 'host-to-client', 'disabled'];

export const DEFAULT_INPUT_SETTINGS = {
  mode: 'rdp',                // 'rdp' | 'teamviewer' | 'desktop' (auto-adjusted by pointerType)
  autoDetectDevice: true,     // Dynamically switch touch <-> mouse without reconnecting
  longPressMs: 420,           // 250..900 ms
  dragThresholdPx: 8,         // px before touch becomes drag
  doubleTapMs: 300,           // ms window for double-tap / double-tap-drag
  relativeSensitivity: 1.2,   // 0.4..3.0 for TeamViewer relative mode
  relativeAcceleration: 1.0,  // 0.0..2.0 for TeamViewer relative mode
  followCursor: true,         // Auto-pan zoomed viewport to follow cursor in relative mode
  clipboardPolicy: 'bidirectional', // 'bidirectional' | 'host-to-client' | 'disabled'
  releaseCaptureHotkey: 'Ctrl+Alt+Pause', // Customizable hotkey to exit Desktop capture mode
  toolbarVisible: true,
  toolbarSize: 'm',           // 's' | 'm' | 'l'
  toolbarOpacity: 0.92,       // 0.4..1.0
  toolbarX: null,             // null = default anchor
  toolbarY: null,
};

const STORAGE_KEY = 'tailremote_extend.inputSettings.v1';

export function clampNumber(value, min, max, fallback) {
  const n = Number(value);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

export function normalizeInputSettings(raw = {}) {
  const src = raw && typeof raw === 'object' ? raw : {};
  return {
    mode: OPERATION_MODES.includes(src.mode) ? src.mode : DEFAULT_INPUT_SETTINGS.mode,
    autoDetectDevice: src.autoDetectDevice !== undefined ? Boolean(src.autoDetectDevice) : DEFAULT_INPUT_SETTINGS.autoDetectDevice,
    longPressMs: Math.round(clampNumber(src.longPressMs, 250, 900, DEFAULT_INPUT_SETTINGS.longPressMs)),
    dragThresholdPx: Math.round(clampNumber(src.dragThresholdPx, 4, 24, DEFAULT_INPUT_SETTINGS.dragThresholdPx)),
    doubleTapMs: Math.round(clampNumber(src.doubleTapMs, 180, 500, DEFAULT_INPUT_SETTINGS.doubleTapMs)),
    relativeSensitivity: Number(clampNumber(src.relativeSensitivity, 0.4, 3.0, DEFAULT_INPUT_SETTINGS.relativeSensitivity).toFixed(2)),
    relativeAcceleration: Number(clampNumber(src.relativeAcceleration, 0.0, 2.0, DEFAULT_INPUT_SETTINGS.relativeAcceleration).toFixed(2)),
    followCursor: src.followCursor !== undefined ? Boolean(src.followCursor) : DEFAULT_INPUT_SETTINGS.followCursor,
    clipboardPolicy: CLIPBOARD_POLICIES.includes(src.clipboardPolicy) ? src.clipboardPolicy : DEFAULT_INPUT_SETTINGS.clipboardPolicy,
    releaseCaptureHotkey: typeof src.releaseCaptureHotkey === 'string' && src.releaseCaptureHotkey.trim()
      ? src.releaseCaptureHotkey.trim()
      : DEFAULT_INPUT_SETTINGS.releaseCaptureHotkey,
    toolbarVisible: src.toolbarVisible !== undefined ? Boolean(src.toolbarVisible) : DEFAULT_INPUT_SETTINGS.toolbarVisible,
    toolbarSize: ['s', 'm', 'l'].includes(src.toolbarSize) ? src.toolbarSize : DEFAULT_INPUT_SETTINGS.toolbarSize,
    toolbarOpacity: Number(clampNumber(src.toolbarOpacity, 0.4, 1.0, DEFAULT_INPUT_SETTINGS.toolbarOpacity).toFixed(2)),
    toolbarX: Number.isFinite(Number(src.toolbarX)) ? Number(src.toolbarX) : null,
    toolbarY: Number.isFinite(Number(src.toolbarY)) ? Number(src.toolbarY) : null,
  };
}

export function loadInputSettings(storage = typeof localStorage !== 'undefined' ? localStorage : null, defaultTouchViewer = false) {
  const defaults = { ...DEFAULT_INPUT_SETTINGS, mode: defaultTouchViewer ? 'rdp' : 'desktop' };
  if (!storage) return defaults;
  try {
    const raw = storage.getItem(STORAGE_KEY);
    if (!raw) return defaults;
    return normalizeInputSettings({ ...defaults, ...JSON.parse(raw) });
  } catch {
    return defaults;
  }
}

export function saveInputSettings(settings, storage = typeof localStorage !== 'undefined' ? localStorage : null) {
  const normalized = normalizeInputSettings(settings);
  if (!storage) return normalized;
  try {
    storage.setItem(STORAGE_KEY, JSON.stringify(normalized));
  } catch {}
  return normalized;
}

/**
 * Resolves effective operation mode from live pointerType ('mouse' | 'pen' | 'touch'),
 * without relying solely on user-agent or OS detection.
 */
export function resolveModeForPointer(pointerType, currentMode, autoDetectDevice = true) {
  const normalized = OPERATION_MODES.includes(currentMode) ? currentMode : 'rdp';
  if (!autoDetectDevice) return normalized;
  if (pointerType === 'mouse') return 'desktop';
  if (pointerType === 'pen') return 'rdp'; // S Pen always uses precise absolute positioning
  if (pointerType === 'touch') {
    return normalized === 'teamviewer' ? 'teamviewer' : 'rdp';
  }
  return normalized;
}

/**
 * Computes relative cursor delta in normalized [0..1] display units for TeamViewer mode.
 * Lifting finger and touching elsewhere does NOT jump the cursor — only deltas move it.
 */
export function computeRelativeDelta(dxPx, dyPx, frameWidth, frameHeight, speedPxPerMs = 0, settings = DEFAULT_INPUT_SETTINGS) {
  const fw = Math.max(1, Number(frameWidth) || 1);
  const fh = Math.max(1, Number(frameHeight) || 1);
  const sens = clampNumber(settings?.relativeSensitivity, 0.4, 3.0, 1.2);
  const accel = clampNumber(settings?.relativeAcceleration, 0.0, 2.0, 1.0);
  const speed = Math.max(0, Number.isFinite(speedPxPerMs) ? speedPxPerMs : 0);
  const t = Math.max(0, Math.min(1, (speed - 0.14) / 0.96));
  const smooth = t * t * (3 - 2 * t);
  const gain = sens * (1 + accel * smooth);
  return {
    dx: (dxPx * gain) / fw,
    dy: (dyPx * gain) / fh,
    gain,
  };
}

/**
 * Parses a release-capture hotkey string (e.g. "Ctrl+Alt+Pause" or "Ctrl+Alt+Shift+G").
 */
export function parseHotkeySpec(spec) {
  const parts = String(spec || 'Ctrl+Alt+Pause')
    .split('+')
    .map((p) => p.trim())
    .filter(Boolean);
  const out = { ctrl: false, alt: false, shift: false, meta: false, key: '' };
  for (const part of parts) {
    const low = part.toLowerCase();
    if (low === 'ctrl' || low === 'control') out.ctrl = true;
    else if (low === 'alt' || low === 'option') out.alt = true;
    else if (low === 'shift') out.shift = true;
    else if (low === 'meta' || low === 'win' || low === 'cmd' || low === 'super') out.meta = true;
    else out.key = part;
  }
  return out;
}

export function matchesHotkeyEvent(event, spec) {
  if (!event) return false;
  const parsed = typeof spec === 'string' ? parseHotkeySpec(spec) : spec;
  if (!parsed?.key) return false;
  if (Boolean(event.ctrlKey) !== parsed.ctrl) return false;
  if (Boolean(event.altKey) !== parsed.alt) return false;
  if (Boolean(event.shiftKey) !== parsed.shift) return false;
  if (Boolean(event.metaKey) !== parsed.meta) return false;
  const expected = parsed.key.toLowerCase();
  const code = String(event.code || '').toLowerCase();
  const key = String(event.key || '').toLowerCase();
  if (expected.length === 1) {
    return code === `key${expected}` || code === `digit${expected}` || key === expected;
  }
  return code === expected || key === expected;
}

export function canSyncClipboardDirection(policy, direction) {
  const p = CLIPBOARD_POLICIES.includes(policy) ? policy : 'bidirectional';
  if (p === 'disabled') return false;
  if (direction === 'host-to-client') return p === 'bidirectional' || p === 'host-to-client';
  if (direction === 'client-to-host') return p === 'bidirectional';
  return false;
}

/**
 * Pure gesture disambiguator for 2-finger touch input: distinguishes parallel scroll
 * from pinch zoom without false triggers.
 */
export function classifyTwoFingerGesture(startSpan, currentSpan, totalTravelPx, thresholdPx = 12) {
  const spread = Math.abs(currentSpan - startSpan);
  const travel = Math.max(0, Number(totalTravelPx) || 0);
  if (Math.max(spread, travel) < thresholdPx) return 'pending';
  return spread >= travel * 0.7 && spread >= 10 ? 'pinch' : 'scroll';
}

/**
 * Pure touch gesture recognizer for RDP (absolute) and TeamViewer (relative) modes.
 * Produces abstract pointer actions: move, down, up, dblclick, rightclick.
 */
export function createTouchGestureRecognizer(getSettings = () => DEFAULT_INPUT_SETTINGS) {
  let lastTapAt = 0;
  let lastTapX = 0;
  let lastTapY = 0;
  let active = null;

  function begin(id, x, y, nowMs, mode) {
    const s = getSettings();
    const isDoubleArm =
      (nowMs - lastTapAt) <= s.doubleTapMs &&
      Math.hypot(x - lastTapX, y - lastTapY) <= Math.max(18, s.dragThresholdPx * 3);
    active = {
      id,
      mode,
      startX: x,
      startY: y,
      lastX: x,
      lastY: y,
      startAt: nowMs,
      moved: false,
      longPressed: false,
      dragging: false,
      doubleHoldDrag: isDoubleArm,
    };
    return { isDoubleArm };
  }

  function move(id, x, y) {
    if (!active || active.id !== id) return { kind: 'none' };
    const s = getSettings();
    const dx = x - active.lastX;
    const dy = y - active.lastY;
    const totalDist = Math.hypot(x - active.startX, y - active.startY);
    active.lastX = x;
    active.lastY = y;

    if (!active.moved && totalDist < s.dragThresholdPx) {
      return { kind: 'none' };
    }
    const firstMove = !active.moved;
    active.moved = true;

    if (active.mode === 'rdp') {
      if (!active.dragging && !active.longPressed) {
        active.dragging = true;
        return { kind: 'drag-start', startX: active.startX, startY: active.startY, x, y, dx, dy };
      }
      return { kind: 'drag-move', x, y, dx, dy };
    }

    // TeamViewer relative mode:
    if (active.doubleHoldDrag && !active.dragging) {
      active.dragging = true;
      return { kind: 'relative-drag-start', dx, dy };
    }
    return { kind: active.dragging ? 'relative-drag-move' : 'relative-move', dx, dy, firstMove };
  }

  function triggerLongPress(id) {
    if (!active || active.id !== id || active.moved || active.dragging) return { kind: 'none' };
    active.longPressed = true;
    return { kind: 'right-click', x: active.startX, y: active.startY, mode: active.mode };
  }

  function end(id, nowMs) {
    if (!active || active.id !== id) return { kind: 'none' };
    const g = active;
    active = null;
    if (g.longPressed) return { kind: 'none' };
    if (g.dragging) return { kind: 'drag-end', x: g.lastX, y: g.lastY, mode: g.mode };
    if (!g.moved) {
      const s = getSettings();
      const isDouble =
        g.doubleHoldDrag ||
        ((nowMs - lastTapAt) <= s.doubleTapMs && Math.hypot(g.startX - lastTapX, g.startY - lastTapY) <= 28);
      if (isDouble) {
        lastTapAt = 0;
        return { kind: 'double-click', x: g.startX, y: g.startY, mode: g.mode };
      }
      lastTapAt = nowMs;
      lastTapX = g.startX;
      lastTapY = g.startY;
      return { kind: 'left-click', x: g.startX, y: g.startY, mode: g.mode };
    }
    return { kind: 'none' };
  }

  function cancel() {
    const wasDragging = Boolean(active?.dragging);
    active = null;
    return wasDragging ? { kind: 'drag-end' } : { kind: 'none' };
  }

  return { begin, move, triggerLongPress, end, cancel, get active() { return active; } };
}
