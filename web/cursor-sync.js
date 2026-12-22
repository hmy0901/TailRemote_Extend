// Video-FPS-independent cursor synchronization controller.
// Reconciles authoritative Windows host cursor state (opcode 0x17) with low-latency
// local client pointer prediction, multi-display routing, and zero double-cursor rules.

const clamp01 = (v) => (Number.isFinite(v) ? Math.max(0, Math.min(1, v)) : 0.5);

export function resolvePredictionWindowMs(rttMs) {
  const rtt = Number.isFinite(rttMs) && rttMs >= 0 ? rttMs : 25;
  return Math.max(45, Math.min(140, Math.round(rtt + 30)));
}

/**
 * Pure controller tracking per-display host cursor states and reconciling them with
 * local client pointer updates.
 */
export function createCursorSyncController({ now = () => performance.now() } = {}) {
  const byDisplay = new Map(); // displayId -> { visible, insideDisplay, embedded, x, y, hotX, hotY, seq, updatedAt }
  let activeDisplayId = null;
  let hostShape = 'default';
  let lastLocalMoveAt = -Infinity;
  let lastLocalX = 0.5;
  let lastLocalY = 0.5;
  let lastLocalDisplayId = null;
  let rttMs = 25;
  let lastEventSource = 'host'; // 'host' | 'local-touch' | 'local-mouse' | 'local-pen'
  let hardwareMouseInStage = false;
  let listeners = new Set();

  function emit(reason) {
    const snap = getState();
    for (const fn of listeners) {
      try { fn(snap, reason); } catch {}
    }
  }

  function setRttMs(nextRtt) {
    if (Number.isFinite(nextRtt) && nextRtt >= 0) {
      rttMs = nextRtt;
    }
  }

  function setActiveDisplay(displayId) {
    activeDisplayId = displayId ? String(displayId) : null;
  }

  function setHardwareMouseInStage(inside) {
    const next = Boolean(inside);
    if (next !== hardwareMouseInStage) {
      hardwareMouseInStage = next;
      emit('hw-mouse');
    }
  }

  function recordLocalPointer(displayId, x, y, source = 'local-mouse') {
    const t = now();
    lastLocalMoveAt = t;
    lastLocalX = clamp01(x);
    lastLocalY = clamp01(y);
    lastLocalDisplayId = displayId ? String(displayId) : activeDisplayId;
    lastEventSource = source;
    if (source === 'local-mouse') hardwareMouseInStage = true;
    emit('local');
  }

  function setHostShape(shape) {
    if (typeof shape !== 'string' || !shape) return;
    if (shape !== hostShape) {
      hostShape = shape;
      emit('shape');
    }
  }

  function applyHostCursorState(displayId, msg) {
    if (!msg || msg.type !== 'cursor-state') return { adopted: false, x: lastLocalX, y: lastLocalY };
    const id = displayId ? String(displayId) : activeDisplayId || 'default';
    const t = now();
    const prev = byDisplay.get(id);
    if (prev && Number.isFinite(msg.seq) && Number.isFinite(prev.seq)) {
      const diff = (msg.seq - prev.seq) & 0xffff;
      if (diff === 0 && msg.x === prev.x && msg.y === prev.y && msg.visible === prev.visible && msg.insideDisplay === prev.insideDisplay) {
        return { adopted: false, x: prev.x, y: prev.y, insideDisplay: prev.insideDisplay, visible: prev.visible, embedded: prev.embedded };
      }
      if (diff > 32768) {
        return { adopted: false, x: prev.x, y: prev.y, insideDisplay: prev.insideDisplay, visible: prev.visible, embedded: prev.embedded };
      }
    }

    const entry = {
      displayId: id,
      visible: Boolean(msg.visible),
      insideDisplay: Boolean(msg.insideDisplay),
      embedded: Boolean(msg.embedded),
      x: clamp01(msg.x),
      y: clamp01(msg.y),
      hotX: Number.isFinite(msg.hotX) ? msg.hotX : 0,
      hotY: Number.isFinite(msg.hotY) ? msg.hotY : 0,
      seq: Number.isFinite(msg.seq) ? msg.seq : 0,
      updatedAt: t,
    };
    byDisplay.set(id, entry);

    const movedByHost = !prev || Math.abs(entry.x - prev.x) > 1e-4 || Math.abs(entry.y - prev.y) > 1e-4 ||
      entry.insideDisplay !== prev.insideDisplay || entry.visible !== prev.visible;
    const withinPrediction = lastLocalDisplayId === id && (t - lastLocalMoveAt) < resolvePredictionWindowMs(rttMs);

    // If user is actively moving client pointer, keep low-latency local prediction unless host
    // disagrees significantly after window expires; if client is idle, always adopt host cursor.
    let adopted = false;
    if (entry.insideDisplay && (!withinPrediction || lastEventSource === 'host')) {
      adopted = true;
      if (movedByHost && !withinPrediction) {
        lastEventSource = 'host';
      }
    } else if (!entry.insideDisplay && id === activeDisplayId && !withinPrediction) {
      adopted = true;
    }

    emit('host');
    return {
      adopted,
      displayId: id,
      x: entry.x,
      y: entry.y,
      visible: entry.visible,
      insideDisplay: entry.insideDisplay,
      embedded: entry.embedded,
      movedByHost,
    };
  }

  /**
   * Resolves which display currently owns the authoritative host cursor (prefers the
   * display reporting insideDisplay=true with the most recent update).
   */
  function getAuthoritativeCursor(preferredDisplayId = null) {
    if (preferredDisplayId) {
      const p = byDisplay.get(String(preferredDisplayId));
      if (p) return p;
    }
    let best = null;
    for (const entry of byDisplay.values()) {
      if (!entry.insideDisplay) continue;
      if (!best || entry.updatedAt > best.updatedAt) best = entry;
    }
    if (best) return best;
    return activeDisplayId ? (byDisplay.get(activeDisplayId) || null) : null;
  }

  /**
   * Computes whether the DOM overlay cursor (#touchCursor) should be displayed, avoiding
   * duplicate local + remote cursors in Desktop Native Mode and hiding embedded/off-screen cursors.
   */
  function shouldRenderOverlayCursor({
    operationMode = 'rdp',
    hardwarePointer = false,
    cursorEmbedded = false,
    hostCursor = null,
    isAllDisplays = false,
  } = {}) {
    if (cursorEmbedded || hostCursor?.embedded) return false;
    if (hostShape === 'none') return false;
    if (hostCursor && !hostCursor.visible) return false;
    if (!isAllDisplays && hostCursor && !hostCursor.insideDisplay) return false;

    // Desktop Native Mode with physical mouse inside the stage uses the styled OS cursor
    // so there is NEVER a double cursor; only show overlay if host physical mouse is moving
    // while local mouse is outside/idle.
    if (operationMode === 'desktop' && (hardwarePointer || hardwareMouseInStage)) {
      return lastEventSource === 'host' && !hardwareMouseInStage;
    }
    // TeamViewer relative touch always needs a visible remote cursor (unless embedded in video).
    if (operationMode === 'teamviewer') return true;
    // RDP absolute touch hides the floating overlay cursor during pure direct touch
    // (preventing a stuck center cursor) and only shows it when the Windows host
    // actively reports cursor-state (0x17) without a local mouse hovering.
    if (operationMode === 'rdp') {
      return Boolean(hostCursor && lastEventSource === 'host' && !hardwareMouseInStage);
    }
    return !hardwarePointer;
  }

  function getState() {
    const auth = getAuthoritativeCursor();
    return {
      activeDisplayId,
      hostShape,
      lastEventSource,
      hardwareMouseInStage,
      rttMs,
      authoritative: auth,
      displays: [...byDisplay.values()],
    };
  }

  function reset() {
    byDisplay.clear();
    hostShape = 'default';
    lastLocalMoveAt = -Infinity;
    lastEventSource = 'host';
    hardwareMouseInStage = false;
    emit('reset');
  }

  function subscribe(fn) {
    listeners.add(fn);
    return () => listeners.delete(fn);
  }

  return {
    setRttMs,
    setActiveDisplay,
    setHardwareMouseInStage,
    recordLocalPointer,
    setHostShape,
    applyHostCursorState,
    getAuthoritativeCursor,
    shouldRenderOverlayCursor,
    getState,
    reset,
    subscribe,
  };
}
