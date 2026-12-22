import { api, getClientId } from './api.js';
import { codecName, createJitterBufferController, setViewerOffer, sortVideoCodecs, supportsEfficientHEVC } from './codec.js';
import { resolveOfferMaxSize } from './display-mode.js';
import { decodeHostMessage, inputSender } from './input-sender.js';
import {
  MAX_ZOOM_SCALE,
  MIN_ZOOM_SCALE,
  clamp,
  clientPointToWorkspaceDisplay,
  computeViewportTransform,
  computeWorkspaceLayout,
  displayToWorkspacePoint,
  resolveSharedBandwidthPlan,
} from './workspace-layout.js';

/**
 * Multi-display WebRTC workspace coordinator.
 *
 * Uses one independent WebRTC Session (RTCPeerConnection) per active display without
 * modifying TailRTC, sharing a single clientId, enforcing a single audio owner to avoid
 * duplicate audio, pausing hidden streams and requesting keyframes on resume, and
 * routing cross-display pointer/keyboard/drag input seamlessly.
 */
export function createMultiDisplayWorkspace({
  stage,
  canvas,
  getHost,
  getPrefs,
  touchViewer,
  cursorSync,
  onStatusChange,
  onInputFocusDisplay,
  onCursorShape,
}) {
  const streams = new Map(); // displayId -> StreamEntry
  let activeDisplays = [];
  let arrangement = 'horizontal';
  let customOffsets = {};
  let viewState = { mode: 'fit', zoom: 1.0, panX: 0, panY: 0 };
  let layout = computeWorkspaceLayout([], { arrangement });
  let transform = null;
  let audioOwnerId = null;
  let activeFocusDisplayId = null;
  let activeDragDisplayId = null;
  let activeDragButtons = 0;
  let enabled = false;
  let generation = 0;

  function getViewport() {
    const r = stage.getBoundingClientRect();
    return { left: r.left, top: r.top, width: r.width, height: r.height };
  }

  function applyLayoutToDom() {
    if (!enabled || !canvas) return;
    layout = computeWorkspaceLayout(activeDisplays, { arrangement, customOffsets });
    const viewport = getViewport();
    transform = computeViewportTransform(viewport, layout, {
      ...viewState,
      dpr: window.devicePixelRatio || 1,
    });
    if (!transform) return;
    viewState.panX = transform.panX;
    viewState.panY = transform.panY;

    canvas.style.width = `${layout.width}px`;
    canvas.style.height = `${layout.height}px`;
    canvas.style.transform = `translate3d(${transform.offsetX}px, ${transform.offsetY}px, 0) scale(${transform.scale})`;

    for (const tile of layout.tiles) {
      const entry = streams.get(tile.id);
      if (!entry?.tileEl) continue;
      entry.tileEl.style.left = `${tile.x}px`;
      entry.tileEl.style.top = `${tile.y}px`;
      entry.tileEl.style.width = `${tile.width}px`;
      entry.tileEl.style.height = `${tile.height}px`;
      entry.tileEl.hidden = false;
    }
    onStatusChange?.({
      enabled,
      layout,
      transform,
      streamCount: activeDisplays.length,
      arrangement,
      zoomPct: transform.zoomPct,
    });
  }

  async function pauseStream(entry, paused) {
    if (!entry || entry.paused === paused) return;
    entry.paused = paused;
    if (entry.id) {
      await api('/api/sessions/' + encodeURIComponent(entry.id) + '/stream', 'POST', {
        paused,
      }).catch(() => {});
    }
    if (!paused) {
      entry.sendRaw?.('request-keyframe');
      entry.video?.play?.().catch?.(() => {});
    }
  }

  async function connectTileStream(display, wantAudio, perStreamMbps, gen) {
    const host = getHost();
    const prefs = getPrefs();
    if (!host || !prefs || !window.RTCPeerConnection) return null;

    const tileEl = document.createElement('div');
    tileEl.className = 'wsTile';
    tileEl.dataset.displayId = display.id;
    const videoEl = document.createElement('video');
    videoEl.className = 'wsVideo';
    videoEl.autoplay = true;
    videoEl.playsInline = true;
    videoEl.muted = !wantAudio || !prefs.audio;
    const badgeEl = document.createElement('span');
    badgeEl.className = 'wsTileBadge';
    badgeEl.textContent = display.name || display.id;
    tileEl.append(videoEl, badgeEl);
    canvas.append(tileEl);

    const pc = new RTCPeerConnection({ iceServers: [] });
    const channel = pc.createDataChannel('input');
    channel.binaryType = 'arraybuffer';
    const mouseChannel = pc.createDataChannel('mouse', { ordered: false, maxRetransmits: 0 });
    const sendInput = inputSender(channel, mouseChannel);
    const jb = createJitterBufferController(
      pc,
      () => enabled && streams.get(display.id) === entry,
      () => getPrefs()?.profile || 'balanced',
    );

    const entry = {
      displayId: display.id,
      display,
      pc,
      channel,
      mouseChannel,
      sendInput,
      stopJb: jb.stop,
      refreshJb: jb.refresh,
      sendRaw: (text) => {
        if (channel.readyState !== 'open') return false;
        channel.send(text);
        return true;
      },
      tileEl,
      video: videoEl,
      id: null,
      audio: wantAudio,
      paused: false,
      stream: new MediaStream(),
    };
    channel.onmessage = ({ data }) => {
      if (streams.get(display.id) !== entry) return;
      if (!(data instanceof ArrayBuffer || ArrayBuffer.isView(data))) return;
      const msg = decodeHostMessage(data);
      if (!msg) return;
      if (msg.type === 'cursor-state') {
        cursorSync?.applyHostCursorState(display.id, msg);
      } else if (msg.type === 'cursor-shape' && typeof msg.cursor === 'string') {
        cursorSync?.setHostShape(msg.cursor);
        onCursorShape?.(msg.cursor, display.id);
      } else if (msg.type === 'cursor-embedded') {
        entry.tileEl.classList.toggle('cursor-embedded', Boolean(msg.embedded));
      }
    };
    streams.set(display.id, entry);
    applyLayoutToDom();

    pc.ontrack = ({ track, receiver }) => {
      if (streams.get(display.id) !== entry) return;
      entry.stream.addTrack(track);
      if (track.kind === 'video') {
        jb.setReceiver(receiver);
        videoEl.srcObject = entry.stream;
        videoEl.play().catch(() => {
          videoEl.muted = true;
          videoEl.play().catch(() => {});
        });
      }
    };

    pc.onconnectionstatechange = () => {
      if (streams.get(display.id) !== entry) return;
      if (pc.connectionState === 'connected') {
        jb.start();
      } else if (pc.connectionState === 'disconnected' || pc.connectionState === 'failed' || pc.connectionState === 'closed') {
        jb.stop();
      }
      if (pc.connectionState === 'failed') {
        // Auto-recover individual display stream without disturbing sibling streams
        setTimeout(() => {
          if (enabled && streams.get(display.id) === entry && document.visibilityState === 'visible') {
            retireEntry(entry, { deleteRemote: true });
            const liveDisplay = (getHost()?.displays || []).find((d) => d.id === display.id);
            if (liveDisplay) {
              const plan = resolveSharedBandwidthPlan(activeDisplays.length, { dataSaver: Boolean(getPrefs()?.dataSaver) });
              void connectTileStream(liveDisplay, audioOwnerId === liveDisplay.id, plan.perStreamMbps, generation);
            }
          }
        }, 1200);
      }
    };

    try {
      const transceiver = pc.addTransceiver('video', { direction: 'recvonly' });
      const localCodecs = RTCRtpReceiver.getCapabilities?.('video')?.codecs || [];
      const streamGeometry = {
        pixelWidth: Math.max(2, Math.floor(Math.round(display.pixelWidth || display.width || 1920) / 2) * 2),
        pixelHeight: Math.max(2, Math.floor(Math.round(display.pixelHeight || display.height || 1080) / 2) * 2),
      };
      const rawFps = Number(prefs.fps) || 60;
      const targetFps = prefs.dataSaver ? 30 : Math.min(120, Math.max(30, rawFps));
      const autoHEVC = prefs.codec === 'auto' &&
        await supportsEfficientHEVC(host.codecs, localCodecs, streamGeometry, targetFps);
      const preferred = codecName(prefs.codec === 'auto' ? (autoHEVC ? 'H265' : 'H264') : prefs.codec);
      if (localCodecs.length && transceiver.setCodecPreferences) {
        transceiver.setCodecPreferences(sortVideoCodecs(localCodecs, preferred, autoHEVC, false));
      }
      if (wantAudio && prefs.audio) {
        pc.addTransceiver('audio', { direction: 'recvonly' });
      }
      const offerMeta = await setViewerOffer(pc, streamGeometry, targetFps, prefs.codec, false);
      if (gen !== generation) {
        retireEntry(entry, { deleteRemote: false });
        return null;
      }
      const req = {
        sdp: pc.localDescription.sdp,
        displayID: display.id,
        fps: targetFps,
        audio: Boolean(wantAudio && prefs.audio),
        showCursor: false,
        clientId: getClientId(),
        multiDevice: true,
        profile: prefs.profile || 'balanced',
      };
      if (perStreamMbps) req.maxBitrateMbps = perStreamMbps;
      if (prefs.codec !== 'auto') req.codec = prefs.codec;
      else if (autoHEVC) req.preferredCodec = 'H265';
      if (offerMeta?.hevcLevel) req.hevcLevel = offerMeta.hevcLevel;
      const maxSize = resolveOfferMaxSize(touchViewer, streamGeometry, Boolean(prefs.dataSaver));
      if (maxSize) {
        req.maxWidth = maxSize.maxWidth;
        req.maxHeight = maxSize.maxHeight;
      }
      const answer = await api('/api/offer', 'POST', req);
      entry.id = answer.sessionID;
      if (gen !== generation) {
        retireEntry(entry, { deleteRemote: true });
        return null;
      }
      await pc.setRemoteDescription({ type: 'answer', sdp: answer.sdp });
      return entry;
    } catch {
      retireEntry(entry, { deleteRemote: Boolean(entry.id) });
      return null;
    }
  }

  function retireEntry(entry, { deleteRemote = true, pageExit = false } = {}) {
    if (!entry) return;
    if (streams.get(entry.displayId) === entry) {
      streams.delete(entry.displayId);
    }
    entry.stopJb?.();
    entry.sendInput?.cancelPending?.();
    entry.sendRaw?.('release-inputs');
    try { entry.pc.close(); } catch {}
    if (entry.video) entry.video.srcObject = null;
    entry.tileEl?.remove?.();
    if (deleteRemote && entry.id) {
      fetch('/api/sessions/' + encodeURIComponent(entry.id), {
        method: 'DELETE',
        keepalive: pageExit,
      }).catch(() => {});
    }
  }

  async function setActiveDisplays(displays) {
    const gen = ++generation;
    activeDisplays = Array.isArray(displays) ? displays.slice() : [];
    const activeSet = new Set(activeDisplays.map((d) => d.id));
    audioOwnerId = activeDisplays.find((d) => d.primary)?.id || activeDisplays[0]?.id || null;
    if (!activeFocusDisplayId || !activeSet.has(activeFocusDisplayId)) {
      activeFocusDisplayId = audioOwnerId;
    }

    // Pause hidden streams instead of tearing down immediately, so hot-switching stays instant.
    for (const [id, entry] of streams.entries()) {
      if (!activeSet.has(id)) {
        entry.tileEl.hidden = true;
        entry.sendRaw?.('release-inputs');
        void pauseStream(entry, true);
      }
    }

    const plan = resolveSharedBandwidthPlan(activeDisplays.length, {
      dataSaver: Boolean(getPrefs()?.dataSaver),
    });

    const tasks = [];
    for (const disp of activeDisplays) {
      const existing = streams.get(disp.id);
      if (existing && existing.pc.connectionState !== 'failed' && existing.pc.connectionState !== 'closed') {
        existing.display = disp;
        existing.tileEl.hidden = false;
        void pauseStream(existing, false);
        if (existing.id && plan.perStreamMbps) {
          void api('/api/sessions/' + encodeURIComponent(existing.id) + '/stream', 'POST', {
            updateBitrate: true,
            maxBitrateMbps: plan.perStreamMbps,
            paused: false,
          }).catch(() => {});
        }
      } else {
        if (existing) retireEntry(existing, { deleteRemote: true });
        tasks.push(connectTileStream(disp, disp.id === audioOwnerId, plan.perStreamMbps, gen));
      }
    }
    applyLayoutToDom();
    await Promise.all(tasks);
    applyLayoutToDom();
  }

  function enable(displays, opts = {}) {
    enabled = true;
    if (opts.arrangement) arrangement = opts.arrangement;
    if (opts.customOffsets) customOffsets = { ...opts.customOffsets };
    if (canvas) canvas.hidden = false;
    return setActiveDisplays(displays);
  }

  function disable({ deleteRemote = true, pageExit = false } = {}) {
    enabled = false;
    ++generation;
    activeDragDisplayId = null;
    activeDragButtons = 0;
    for (const entry of [...streams.values()]) {
      retireEntry(entry, { deleteRemote, pageExit });
    }
    streams.clear();
    activeDisplays = [];
    transform = null;
    if (canvas) canvas.hidden = true;
  }

  function setArrangement(next) {
    if (!['horizontal', 'vertical', 'actual', 'custom'].includes(next)) return;
    arrangement = next;
    viewState.panX = 0;
    viewState.panY = 0;
    applyLayoutToDom();
  }

  function setCustomOffset(displayId, x, y) {
    customOffsets = { ...customOffsets, [displayId]: { x, y } };
    if (arrangement === 'custom') applyLayoutToDom();
  }

  function setZoomMode(mode, zoomValue = null) {
    if (mode === 'fit') {
      viewState = { mode: 'fit', zoom: 1.0, panX: 0, panY: 0 };
    } else if (mode === 'actual') {
      viewState = { mode: 'actual', zoom: 1.0, panX: 0, panY: 0 };
    } else {
      const nextZoom = clamp(zoomValue ?? viewState.zoom, MIN_ZOOM_SCALE, MAX_ZOOM_SCALE);
      viewState = { ...viewState, mode: 'custom', zoom: nextZoom };
    }
    applyLayoutToDom();
  }

  function stepZoom(delta) {
    const base = viewState.mode === 'fit' ? 1.0 : (transform?.zoom ?? viewState.zoom);
    setZoomMode('custom', clamp(Number((base + delta).toFixed(2)), MIN_ZOOM_SCALE, MAX_ZOOM_SCALE));
  }

  function panBy(dx, dy) {
    viewState.panX += dx;
    viewState.panY += dy;
    applyLayoutToDom();
  }

  function mapClientPoint(clientX, clientY, clampToNearest = false) {
    if (!enabled || !transform) return null;
    return clientPointToWorkspaceDisplay(clientX, clientY, getViewport(), layout, transform, {
      clampToNearest,
    });
  }

  function routePointerEvent(kind, clientX, clientY, payload) {
    const dragging = Boolean(activeDragButtons) || kind === 'up';
    const hit = mapClientPoint(clientX, clientY, dragging);
    if (!hit) return false;
    const entry = streams.get(hit.displayId);
    if (!entry) return false;

    activeFocusDisplayId = hit.displayId;
    onInputFocusDisplay?.(hit.displayId);

    if (kind === 'down') {
      activeDragDisplayId = hit.displayId;
      activeDragButtons = payload.buttons || (1 << (payload.button || 0));
      return entry.sendInput({ ...payload, type: 'pointer', action: 'down', x: hit.x, y: hit.y });
    }
    if (kind === 'move') {
      return entry.sendInput({ ...payload, type: 'pointer', action: 'move', x: hit.x, y: hit.y });
    }
    if (kind === 'up') {
      const originId = activeDragDisplayId;
      activeDragButtons = payload.buttons || 0;
      if (!activeDragButtons) activeDragDisplayId = null;

      if (originId && originId !== hit.displayId) {
        // Cross-display drag drop: move Windows cursor to destination display,
        // then release the held button on the origin session WITHOUT warping cursor back!
        entry.sendInput({
          type: 'pointer',
          action: 'move',
          x: hit.x,
          y: hit.y,
          buttons: 1,
          modifiers: payload.modifiers || 0,
        });
        const originEntry = streams.get(originId);
        if (originEntry) {
          originEntry.sendInput({
            type: 'button-up-no-warp',
            button: payload.button || 0,
            modifiers: payload.modifiers || 0,
          });
        }
        return true;
      }
      return entry.sendInput({ ...payload, type: 'pointer', action: 'up', x: hit.x, y: hit.y });
    }
    if (kind === 'wheel') {
      return entry.sendInput({ ...payload, type: 'wheel', x: hit.x, y: hit.y });
    }
    return false;
  }

  function routeKeyOrTextEvent(event) {
    const targetId = activeFocusDisplayId || audioOwnerId;
    const entry = (targetId && streams.get(targetId)) || [...streams.values()][0];
    if (!entry) return false;
    return entry.sendInput(event);
  }

  function releaseAllInputs() {
    activeDragDisplayId = null;
    activeDragButtons = 0;
    for (const entry of streams.values()) {
      entry.sendInput?.cancelPending?.();
      entry.sendRaw?.('release-inputs');
    }
  }

  function setAudioMuted(muted) {
    for (const [id, entry] of streams.entries()) {
      if (entry.video) {
        entry.video.muted = muted || id !== audioOwnerId;
      }
    }
  }

  function recoverOnForeground() {
    if (!enabled) return;
    for (const entry of streams.values()) {
      if (!entry.paused) {
        entry.sendRaw?.('request-keyframe');
        entry.video?.play?.().catch?.(() => {});
      }
    }
  }

  const ro = typeof ResizeObserver === 'function' ? new ResizeObserver(() => applyLayoutToDom()) : null;
  ro?.observe(stage);
  window.addEventListener('resize', applyLayoutToDom);
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') recoverOnForeground();
    else releaseAllInputs();
  });
  window.addEventListener('online', recoverOnForeground);

  function mapDisplayPoint(displayId, normX, normY) {
    if (!enabled || !transform) return null;
    return displayToWorkspacePoint(displayId, normX, normY, getViewport(), layout, transform);
  }

  function applyStreamSettings({ fps, profile } = {}) {
    for (const entry of streams.values()) {
      if (entry.paused || !entry.id) continue;
      const body = {};
      if (fps) body.fps = fps;
      if (profile) body.profile = profile;
      if (Object.keys(body).length) {
        void api('/api/sessions/' + encodeURIComponent(entry.id) + '/stream', 'POST', body).catch(() => {});
      }
      entry.refreshJb?.();
    }
  }

  function getActiveSession() {
    const id = activeFocusDisplayId || audioOwnerId;
    return (id && streams.get(id)) || [...streams.values()][0] || null;
  }

  return {
    get enabled() { return enabled; },
    get arrangement() { return arrangement; },
    get viewState() { return { ...viewState }; },
    get layout() { return layout; },
    get transform() { return transform; },
    get activeFocusDisplayId() { return activeFocusDisplayId; },
    get streamCount() { return streams.size; },
    enable,
    disable,
    setActiveDisplays,
    setArrangement,
    setCustomOffset,
    setZoomMode,
    stepZoom,
    panBy,
    mapClientPoint,
    mapDisplayPoint,
    applyStreamSettings,
    getActiveSession,
    routePointerEvent,
    routeKeyOrTextEvent,
    releaseAllInputs,
    setAudioMuted,
    recoverOnForeground,
    refreshLayout: applyLayoutToDom,
  };
}
