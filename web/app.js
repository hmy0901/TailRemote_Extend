import { api, getClientId } from './api.js';
import { setAudioOffer } from './codec.js';
import { createCursorSyncController } from './cursor-sync.js';
import { resolveOfferMaxSize, sameOfferMaxSize, viewerMatchTarget } from './display-mode.js';
import { installDisplaySwitcher } from './display-switcher.js';
import { initLanguage, onLanguageChange, t } from './i18n.js';
import { createZoom, createDesktopView } from './zoom.js';
import { installInput } from './input.js';
import {
  loadInputSettings,
  matchesHotkeyEvent,
  resolveModeForPointer,
  saveInputSettings,
} from './input-modes.js';
import { installTransfer } from './transfer.js';
import { installMobileUI } from './mobile-ui.js';
import { createMultiDisplayWorkspace } from './multi-session.js';
import { installPanels } from './panels.js';
import { $, initOverlay } from './overlay.js';
import { codecName, initSession } from './session.js';

function measureViewerHz() {
  return new Promise((resolve) => {
    let done = false;
    const finish = (hz) => {
      if (done) return;
      done = true;
      resolve(hz);
    };
    const fallback = setTimeout(() => finish(60), 400);
    const deltas = [];
    let last = 0;
    const step = (now) => {
      if (done) return;
      if (last) deltas.push(now - last);
      last = now;
      if (deltas.length < 14) {
        requestAnimationFrame(step);
        return;
      }
      clearTimeout(fallback);
      deltas.sort((a, b) => a - b);
      const median = deltas[Math.floor(deltas.length / 2)];
      const hz = median > 0 ? 1000 / median : 60;
      finish(hz >= 110 ? 120 : hz >= 82 ? 90 : 60);
    };
    requestAnimationFrame(step);
  });
}

const DEFAULTS = {
  codec: 'auto',
  dataSaver: false,
  profile: 'balanced',
  fpsPref: 0, // 0 = Auto (60 default, or 90/120 if display/viewer supports), 30, 60, 90, 120
  audio: true,
  touch: 'mouse',
  view: 'fit',
  hud: false,
  hdr: false,
};

startViewer();

function startViewer() {
  initLanguage();
  document.body.classList.add('view-mode');
  const video = $('screen');
  const touchViewer =
    matchMedia('(pointer: coarse)').matches ||
    (navigator.maxTouchPoints > 0 && matchMedia('(max-width: 1024px)').matches && !matchMedia('(pointer: fine)').matches);
  const phoneViewer = touchViewer && Math.min(screen.width, screen.height) < 600;
  document.body.classList.toggle('touch-mode', touchViewer);
  $('viewer').hidden = false;
  $('viewer').classList.remove('booting');
  const stage = $('stage');
  const workspaceCanvas = $('workspaceCanvas');
  const toolbar = $('toolbar');
  const panel = $('panel');
  let host, display, prefs, input, panels, transfer, displaySwitcher, session, overlay, workspace;
  let refreshTouchMode = () => {};
  let hideTimer;
  let viewerHz = 60;
  let selectionGeneration = 0;
  let workspaceMode = 'single'; // 'single' | 'all'
  let workspaceArrangement = 'horizontal';
  let autoExtendOnConnect = true;
  try {
    const savedArr = localStorage.getItem('tailremote_extend.arrangement');
    if (['horizontal', 'vertical', 'actual', 'custom'].includes(savedArr)) workspaceArrangement = savedArr;
    const savedAutoExt = localStorage.getItem('tailremote_extend.autoExtend');
    if (savedAutoExt === '0') autoExtendOnConnect = false;
  } catch {}
  const getAutoExtend = () => autoExtendOnConnect;
  const setAutoExtend = (enabled) => {
    autoExtendOnConnect = Boolean(enabled);
    try { localStorage.setItem('tailremote_extend.autoExtend', autoExtendOnConnect ? '1' : '0'); } catch {}
  };
  let inputSettings = loadInputSettings(undefined, touchViewer);
  let captureActive = false;
  let panToolActive = false;
  const cursorSync = createCursorSyncController();
  const getInputSettings = () => inputSettings;
  const updateInputSettings = (patch) => {
    inputSettings = saveInputSettings({ ...inputSettings, ...patch });
    if (prefs) {
      prefs.touch = inputSettings.mode === 'rdp' ? 'direct' : 'mouse';
      save();
    }
    syncOpModeUi();
    syncFloatingToolbarUi();
    refreshTouchMode?.();
    input?.releaseAll?.();
    input?.syncCursor?.();
  };
  const opModeLabel = (m) => (m === 'rdp' ? 'RDP' : m === 'teamviewer' ? 'TV' : 'Desktop');
  const syncOpModeUi = () => {
    const lbl = $('opModeLabel');
    if (lbl) lbl.textContent = opModeLabel(inputSettings.mode);
    const btn = $('opModeBtn');
    if (btn) btn.dataset.mode = inputSettings.mode;
    const capBtn = $('captureToggleBtn');
    if (capBtn) {
      capBtn.setAttribute('aria-pressed', String(captureActive));
      capBtn.classList.toggle('active', captureActive);
    }
  };
  const setCaptureMode = (active) => {
    const next = Boolean(active);
    if (next === captureActive) return;
    captureActive = next;
    try { window.__trNativeBridge?.setCapture?.(captureActive); } catch {}
    if (captureActive) {
      try { navigator.keyboard?.lock?.(['AltLeft', 'Tab', 'MetaLeft', 'MetaRight']); } catch {}
      try { stage.requestPointerLock?.(); } catch {}
      transfer?.showToast?.(`Capture ON (${inputSettings.releaseCaptureHotkey} to release)`, 3000);
    } else {
      try { navigator.keyboard?.unlock?.(); } catch {}
      try { if (document.pointerLockElement) document.exitPointerLock?.(); } catch {}
      input?.releaseAll?.();
      workspace?.releaseAllInputs?.();
    }
    syncOpModeUi();
  };
  const syncFloatingToolbarUi = () => {
    const ft = $('floatingToolbar');
    if (!ft) return;
    ft.hidden = !inputSettings.toolbarVisible;
    ft.dataset.size = inputSettings.toolbarSize || 'm';
    ft.style.opacity = String(inputSettings.toolbarOpacity ?? 0.92);
    if (Number.isFinite(inputSettings.toolbarX) && Number.isFinite(inputSettings.toolbarY)) {
      ft.style.left = `${inputSettings.toolbarX}px`;
      ft.style.top = `${inputSettings.toolbarY}px`;
      ft.style.right = 'auto';
      ft.style.bottom = 'auto';
    }
    const panBtn = $('ftPanBtn');
    if (panBtn) {
      panBtn.setAttribute('aria-pressed', String(panToolActive));
      panBtn.classList.toggle('active', panToolActive);
    }
  };
  cursorSync.subscribe((snap) => {
    const auth = snap.authoritative;
    if (workspaceMode === 'all' && workspace?.enabled && auth?.insideDisplay) {
      const mapped = workspace.mapDisplayPoint(auth.displayId, auth.x, auth.y);
      const tc = $('touchCursor');
      if (tc && mapped) {
        const show = cursorSync.shouldRenderOverlayCursor({
          operationMode: inputSettings.mode,
          hardwarePointer: false,
          cursorEmbedded: false,
          hostCursor: auth,
          isAllDisplays: true,
        });
        tc.hidden = !show;
        if (show) {
          tc.style.transform = `translate3d(${mapped.x.toFixed(1)}px,${mapped.y.toFixed(1)}px,0)`;
        }
      }
      return;
    }
    if (auth && auth.displayId === display?.id && snap.lastEventSource === 'host') {
      if (auth.insideDisplay && auth.visible) {
        input?.applyHostCursor?.(auth.x, auth.y);
      } else {
        input?.syncCursor?.();
      }
    } else {
      input?.syncCursor?.();
    }
  });
  const getWorkspaceMode = () => workspaceMode;
  const getWorkspaceArrangement = () => workspaceArrangement;
  const setWorkspaceArrangement = (next) => {
    if (!['horizontal', 'vertical', 'actual', 'custom'].includes(next)) return;
    workspaceArrangement = next;
    try { localStorage.setItem('tailremote_extend.arrangement', next); } catch {}
    workspace?.setArrangement(next);
  };
  const syncZoomReadout = () => {
    const btn = $('zoomLevelBtn');
    if (!btn) return;
    if (workspaceMode === 'all' && workspace?.enabled) {
      const st = workspace.viewState;
      const tr = workspace.transform;
      btn.textContent = st.mode === 'fit' ? 'Fit' : st.mode === 'actual' ? '1:1' : `${tr?.zoomPct ?? Math.round(st.zoom * 100)}%`;
      return;
    }
    if (!touchViewer && zoom) {
      btn.textContent = zoom.viewMode === 'fit' ? 'Fit' : zoom.viewMode === 'actual' ? '1:1' : `${zoom.zoomPct}%`;
    } else if (touchViewer && zoom) {
      btn.textContent = zoom.scale <= 1.01 ? 'Fit' : `${Math.round(zoom.scale * 100)}%`;
    }
  };
  const syncWorkspaceAllButton = () => {
    const btn = $('workspaceAllBtn');
    if (!btn) return;
    const count = host?.displays?.length || 0;
    btn.hidden = count < 2;
    btn.classList.toggle('active', workspaceMode === 'all');
    btn.setAttribute('aria-pressed', String(workspaceMode === 'all'));
  };

  const getHost = () => host;
  const getDisplay = () => display;
  const syncCursorBaked = () => {
    stage.classList.toggle('cursor-baked', !touchViewer && Boolean(display?.cursorBaked));
  };
  const setDisplay = (next) => {
    display = next;
    cursorSync.setActiveDisplay(display?.id);
    syncCursorBaked();
    displaySwitcher?.refresh();
  };
  const getPrefs = () => prefs;
  let swapCtrlCmd = false;
  try {
    swapCtrlCmd = localStorage.getItem('tailremote.swapCtrlCmd') === '1';
  } catch {}
  const getSwapCtrlCmd = () => swapCtrlCmd;
  const setSwapCtrlCmd = (enabled) => {
    swapCtrlCmd = Boolean(enabled);
    try {
      localStorage.setItem('tailremote.swapCtrlCmd', swapCtrlCmd ? '1' : '0');
    } catch {}
    input?.releaseAll?.();
  };
  const getCurrent = () => session?.current;
  const beginSelection = () => ++selectionGeneration;
  const getSelectionGeneration = () => selectionGeneration;
  const isSelectionCurrent = (generation) => generation === selectionGeneration;

  function availableFps() {
    const rawHost = Number(display?.refreshRate) || 60;
    const hostHz = rawHost >= 110 ? 120 : rawHost >= 82 ? 90 : 60;
    const cap = Math.min(hostHz, viewerHz);
    return [30, 60, 90, 120].filter((f) => f <= cap);
  }
  function streamMode(p = prefs) {
    const dataSaver = Boolean(p?.dataSaver);
    const tiers = availableFps();
    if (dataSaver) {
      return { fps: 30, maxBitrateMbps: 3 };
    }
    const req = Number(p?.fpsPref) || 0;
    let fps;
    if (req > 0) {
      fps = req >= 110 ? 120 : req >= 82 ? 90 : req >= 45 ? 60 : 30;
    } else {
      fps = tiers[tiers.length - 1] || 60;
    }
    return {
      fps,
      maxBitrateMbps: null,
    };
  }

  const viewerHzReady = measureViewerHz().then((hz) => {
    viewerHz = hz;
    if (display && prefs && !prefs.dataSaver) {
      const nextFps = streamMode(prefs).fps;
      if (nextFps > prefs.fps) {
        prefs.fps = nextFps;
        refreshBadges();
        const cur = getCurrent();
        if (cur?.id && cur.pc?.connectionState === 'connected') {
          api('/api/sessions/' + encodeURIComponent(cur.id) + '/stream', 'POST', {
            fps: nextFps,
            updateBitrate: true,
            maxBitrateMbps: null,
          }).catch(() => {});
        }
      }
    }
    return hz;
  });

  const prefKey = () => 'tailremote.display.' + display.id;
  function save() {
    if (!display || !prefs) return;
    try {
      localStorage.setItem(prefKey(), JSON.stringify(prefs));
    } catch {}
  }
  const setLabel = (id, text) => {
    const el = $(id);
    const label = el.querySelector('.btnLabel');
    if (label) label.textContent = text;
    else el.textContent = text;
  };

  function refreshBadges() {
    if (!display || !prefs) return;
    const isWin = host?.platform === 'windows';
    const target = viewerMatchTarget(host?.platform);
    const curW = isWin ? (display.pixelWidth || display.width) : display.width;
    const curH = isWin ? (display.pixelHeight || display.height) : display.height;
    const mismatch = !phoneViewer && (curW !== target.width || curH !== target.height);
    $('displayMismatchDot').hidden = !mismatch;
    setLabel('qualityButton', prefs.dataSaver ? t('panel.dataSaver') : t('panel.auto'));
    $('qualityButton').title = t('toolbar.streamTitle');
  }

  function restoreStageFocus(expectedEl) {
    if (panel.open || !$('connection').hidden) return;
    const active = document.activeElement;
    if (
      !active ||
      active === document.body ||
      active === document.documentElement ||
      (expectedEl && (active === expectedEl || expectedEl.contains?.(active)))
    ) {
      stage.focus({ preventScroll: true });
    }
  }

  function refreshSound() {
    if (!prefs) return;
    const active = prefs.audio && !video.muted;
    setLabel('sound', t('toolbar.sound'));
    $('sound').setAttribute('aria-pressed', String(active));
    $('sound').title = active ? t('toolbar.mute') : t('toolbar.unmute');
  }

  $('sound').onclick = async () => {
    const activeSession = getCurrent();
    if (!prefs || !activeSession?.id) return;
    const enable = !(prefs.audio && !video.muted);
    prefs.audio = enable;
    save();
    video.muted = !enable;
    workspace?.setAudioMuted?.(!enable);
    refreshSound();
    if (!enable) {
      restoreStageFocus($('sound'));
      return;
    }
    const sound = $('sound');
    sound.title = t('toolbar.sound');
    const playing = video.play().then(() => null, (error) => error);
    try {
      if (!activeSession.audio) {
        sound.disabled = true;
        activeSession.pc.addTransceiver('audio', { direction: 'recvonly' });
        await setAudioOffer(activeSession.pc);
        const answer = await api('/api/sessions/' + encodeURIComponent(activeSession.id) + '/audio', 'POST', {
          sdp: activeSession.pc.localDescription.sdp,
        });
        if (getCurrent() !== activeSession) return;
        await activeSession.pc.setRemoteDescription({ type: 'answer', sdp: answer.sdp });
        activeSession.audio = true;
      }
      const playbackError = await playing;
      if (playbackError) throw playbackError;
    } catch (error) {
      if (getCurrent() !== activeSession) return;
      video.muted = true;
      prefs.audio = false;
      save();
      refreshSound();
      sound.title = t('toolbar.unmute');
    } finally {
      if (getCurrent() === activeSession) sound.disabled = false;
      restoreStageFocus(sound);
    }
  };

  // Hide the toolbar fullscreen toggle in macOS standalone --app= windows; keep it on Windows.
  const isMacClient = /Mac/i.test(navigator.platform || navigator.userAgent) && !/iPhone|iPad|iPod/i.test(navigator.userAgent);
  const isMacStandalone = () =>
    isMacClient &&
    window.matchMedia('(display-mode: standalone), (display-mode: minimal-ui), (display-mode: window-controls-overlay)').matches;
  const isOsFullscreen = () =>
    !document.fullscreenElement &&
    (window.matchMedia('(display-mode: fullscreen)').matches ||
      (window.innerWidth >= screen.width - 2 && window.innerHeight >= screen.availHeight - 2));
  const syncFullscreenButton = () => {
    const active = Boolean(document.fullscreenElement);
    const hideFull = !document.fullscreenEnabled || isMacStandalone() || (!active && isOsFullscreen());
    setLabel('full', active ? t('toolbar.exitFullscreen') : t('toolbar.fullscreen'));
    $('full').dataset.fullscreen = String(active);
    $('full').hidden = hideFull;
    const prev = $('full').previousElementSibling;
    if (prev?.classList.contains('divider')) prev.hidden = hideFull;
  };
  document.addEventListener('fullscreenchange', () => {
    const active = Boolean(document.fullscreenElement);
    syncFullscreenButton();
    refreshBadges();
    if (active) navigator.keyboard?.lock?.()?.catch?.(() => {});
    else {
      navigator.keyboard?.unlock?.();
      input?.releaseAll?.();
    }
  });
  const onViewportChange = () => {
    syncFullscreenButton();
    refreshBadges();
  };
  window.addEventListener('resize', onViewportChange);
  screen?.orientation?.addEventListener?.('change', onViewportChange);
  syncFullscreenButton();
  $('full').onclick = async () => {
    if (document.fullscreenElement) await document.exitFullscreen();
    else if (!isMacStandalone() && !isOsFullscreen()) await $('viewer').requestFullscreen();
    stage.focus({ preventScroll: true });
  };

  let hasPlayedFirstFrame = false;
  let initialHideUntil = 0;
  let toolbarPinned = localStorage.getItem('tailremote.pinBar') === '1';
  function refreshPin() {
    const btn = $('pinBarButton');
    btn.setAttribute('aria-pressed', String(toolbarPinned));
    btn.title = toolbarPinned ? t('toolbar.unpinTitle') : t('toolbar.pinTitle');
    if (toolbarPinned) {
      clearTimeout(hideTimer);
      toolbar.classList.remove('collapsed');
      $('revealBar').classList.remove('visible');
    } else {
      scheduleHide();
    }
  }
  $('pinBarButton').onclick = () => {
    toolbarPinned = !toolbarPinned;
    localStorage.setItem('tailremote.pinBar', toolbarPinned ? '1' : '0');
    refreshPin();
    restoreStageFocus($('pinBarButton'));
  };
  function reveal(delay = 2400) {
    toolbar.classList.remove('collapsed');
    $('revealBar').classList.remove('visible');
    scheduleHide(delay);
  }
  function collapse() {
    clearTimeout(hideTimer);
    if (!hasPlayedFirstFrame || toolbarPinned || panel.open || !$('connection').hidden) return;
    toolbar.classList.add('collapsed');
    $('revealBar').classList.add('visible');
  }
  function scheduleHide(delay = 2400) {
    clearTimeout(hideTimer);
    if (!hasPlayedFirstFrame || toolbarPinned || panel.open || !$('connection').hidden) return;
    const baseMs = typeof delay === 'number' ? delay : 2400;
    const waitMs = Math.max(baseMs, initialHideUntil - performance.now());
    hideTimer = setTimeout(() => {
      if (toolbarPinned || toolbar.matches(':focus-within') || panel.open) return;
      collapse();
    }, waitMs);
  }
  refreshPin();

  async function load() {
    const generation = beginSelection();
    panels?.closePanel();
    session.stopSession();
    display = null;
    syncCursorBaked();
    displaySwitcher?.refresh();
    prefs = null;
    session.setSuppressAutoReconnect(true);
    try {
      const status = await api('/api/status');
      if (!isSelectionCurrent(generation)) return;
      host = status;
      if (overlay.completedUpdateVersion && status.update?.current !== overlay.completedUpdateVersion) {
        overlay.clearCompletedUpdateVersion();
      }
      overlay.receiveHostUpdate(host.update);
      if (overlay.hostUpdating) return;
      if (host.sameDevice) {
        overlay.showConnection(t('conn.sameDevice'), true);
        $('reconnect').hidden = true;
        return;
      }
      const routeID =
        location.pathname.split('/')[1] === 'display'
          ? decodeURIComponent(location.pathname.split('/')[2] || '')
          : null;
      // Auto-extend on initial Windows connection when enabled and VDD is installed.
      if (
        !routeID &&
        autoExtendOnConnect &&
        host.platform === 'windows' &&
        host.virtualDisplays !== false &&
        host.virtualDisplayDriverInstalled &&
        !host.virtualDisplayDriverDisabled
      ) {
        const myClientId = getClientId();
        let existingVirt = (host.displays || []).find(
          (d) => d.isVirtual && (d.ownerClientId === myClientId || d.ownedByTailRemoteExtend),
        );
        if (!existingVirt) {
          try {
            const primaryDisp = (host.displays || []).find((d) => d.primary) || host.displays?.[0];
            const extW = Math.max(1280, Math.min(3840, primaryDisp?.pixelWidth || 1920));
            const extH = Math.max(720, Math.min(2160, primaryDisp?.pixelHeight || 1080));
            const created = await api('/api/displays', 'POST', {
              clientId: myClientId,
              ensureExtended: true,
              keepOnDisconnect: true,
              width: extW,
              height: extH,
              hiDPI: false,
            });
            if (!isSelectionCurrent(generation)) return;
            const refreshedStatus = await api('/api/status');
            if (!isSelectionCurrent(generation)) return;
            host = refreshedStatus;
            existingVirt = (host.displays || []).find((d) => d.id === created.id) || created;
          } catch {
            // Gracefully fall back to existing display without blocking connection.
          }
        }
        if (existingVirt) {
          syncWorkspaceAllButton();
          await selectDisplay(existingVirt, false, generation, false);
          return;
        }
      }
      const id = routeID ?? localStorage.getItem('tailremote.lastDisplay');
      let next = host.displays.find((d) => d.id === id);
      const fellBackFromRoute = Boolean(routeID && !next);
      next ??= host.displays.find((d) => d.primary) || host.displays[0];
      syncWorkspaceAllButton();
      if (!host.screenRecording && host.platform === 'macos')
        throw new Error(t('conn.needScreenPerm'));
      if (!next) {
        overlay.showConnection(t('conn.noDisplay'), true);
        $('addVirtualButton').hidden = host.virtualDisplays === false;
        return;
      }
      if (fellBackFromRoute) {
        history.replaceState(null, '', '/display/' + encodeURIComponent(next.id));
      }
      await selectDisplay(next, false, generation, false);
    } catch (error) {
      if (!isSelectionCurrent(generation)) return;
      if (error.status === 401 || error.authRequired) {
        overlay.showAuth();
        return;
      }
      const isPrereq = error.message === t('conn.needScreenPerm') || error.message === t('conn.displayGone');
      if (isPrereq) overlay.showConnection(error.message, true);
      else overlay.showConnection(t('conn.failed'), true, { context: 'Web Viewer status', error: error.detail || error.message || String(error) });
    }
  }

  async function enterAllDisplaysWorkspace() {
    if (!host?.displays || host.displays.length < 2) return;
    beginSelection();
    input?.releaseAll?.();
    getCurrent()?.sendRaw?.('release-inputs');
    session.stopSession();
    workspaceMode = 'all';
    video.hidden = true;
    if (workspaceCanvas) workspaceCanvas.hidden = false;
    stage.classList.add('workspace-all');
    syncWorkspaceAllButton();
    setLabel('displayButton', `All (${host.displays.length})`);
    document.title = `${host.name} · All Displays · TailRemote_Extend`;
    $('connection').hidden = true;
    await workspace.enable(host.displays, { arrangement: workspaceArrangement });
    workspace.setAudioMuted(!prefs?.audio);
    syncZoomReadout();
    stage.focus({ preventScroll: true });
  }

  async function selectDisplay(next, push, generation = beginSelection(), matchViewer = false) {
    if (!isSelectionCurrent(generation)) return;
    if (workspaceMode === 'all') {
      workspace?.releaseAllInputs?.();
      workspace?.disable({ deleteRemote: true });
      workspaceMode = 'single';
      video.hidden = false;
      stage.classList.remove('workspace-all');
      syncWorkspaceAllButton();
    }
    input?.releaseAll?.();
    getCurrent()?.sendRaw?.('release-inputs');
    await viewerHzReady;
    if (!isSelectionCurrent(generation)) return;
    // Never mutate Windows display resolution/DPI/refresh rate on display switch or zoom.
    if (next.isVirtual && matchViewer && !phoneViewer && host.platform !== 'windows') {
      const isWin = host.platform === 'windows';
      const target = viewerMatchTarget(host.platform, { virtual: true });
      const curW = isWin ? (next.pixelWidth || next.width) : next.width;
      const curH = isWin ? (next.pixelHeight || next.height) : next.height;
      const curHiDPI = !isWin && (next.pixelWidth || next.width) > next.width;
      if (curW !== target.width || curH !== target.height || curHiDPI !== target.hiDPI) {
        try {
          next = await api('/api/displays/' + encodeURIComponent(next.id) + '/mode', 'POST', target);
        } catch {
          // Keep current virtual mode if the host cannot apply this geometry.
        }
      }
    }
    if (!isSelectionCurrent(generation)) return;
    const prevSession = getCurrent();
    const prevCodec = prefs?.codec;
    const prevHdrActive = Boolean(prefs?.hdr && display?.hdr);
    display = next;
    cursorSync.setActiveDisplay(display?.id);
    syncCursorBaked();
    let saved = {};
    try {
      const parsed = JSON.parse(localStorage.getItem(prefKey()) || '{}');
      if (parsed && typeof parsed === 'object') saved = parsed;
    } catch {}
    prefs = Object.fromEntries(Object.entries(DEFAULTS).map(([key, value]) => [key, saved[key] ?? value]));
    if (saved.dataSaver === undefined) {
      const oldBitrate = String(saved.maxBitrate ?? '');
      prefs.dataSaver = oldBitrate === '1' || oldBitrate === '6' || (typeof saved.fps === 'number' && saved.fps <= 30);
    } else {
      prefs.dataSaver = Boolean(prefs.dataSaver);
    }
    prefs.hdr = Boolean(prefs.hdr);
    prefs.fps = streamMode(prefs).fps;
    if (touchViewer) {
      let hasSavedInputSettings = false;
      try {
        hasSavedInputSettings = Boolean(localStorage.getItem('tailremote_extend.inputSettings.v1'));
      } catch {}
      if (!hasSavedInputSettings) {
        inputSettings = { ...inputSettings, mode: prefs.touch === 'direct' ? 'rdp' : 'teamviewer' };
        syncOpModeUi();
      }
    }
    const hostCodecs = Array.isArray(host.codecs) ? host.codecs : [];
    if (prefs.codec !== 'auto' && !hostCodecs.includes(prefs.codec)) prefs.codec = 'auto';
    localStorage.setItem('tailremote.lastDisplay', display.id);
    const path = '/display/' + encodeURIComponent(display.id);
    if (push) history.pushState(null, '', path);
    else if (location.pathname !== path) history.replaceState(null, '', path);
    document.title =
      host.displays.length > 1
        ? host.name + ' · ' + display.name + ' · TailRemote_Extend'
        : host.name + ' · TailRemote_Extend';
    if (!touchViewer) zoom.setViewMode(prefs.view);
    syncZoomReadout();
    syncWorkspaceAllButton();
    setLabel('displayButton', display.name);
    $('displayButton').title = t('toolbar.displayTitle');
    displaySwitcher?.refresh();
    refreshBadges();
    refreshTouchMode();
    refreshSound();
    overlay.resetWeakNetworkDetector();
    overlay.refreshHud();
    if (
      prevSession?.id &&
      getCurrent() === prevSession &&
      prevSession.pc?.connectionState === 'connected' &&
      !overlay.hostUpdating &&
      prevCodec === prefs.codec &&
      prevHdrActive === Boolean(prefs.hdr && display.hdr) &&
      !(prefs.audio && !prevSession.audio) &&
      sameOfferMaxSize(prevSession.offerMaxSize, resolveOfferMaxSize(touchViewer, display, Boolean(prefs.dataSaver)))
    ) {
      try {
        while (prevSession.switching) {
          await prevSession.switching;
          if (!isSelectionCurrent(generation) || getCurrent() !== prevSession) return;
        }
        const mode = streamMode(prefs);
        const switchReq = api('/api/sessions/' + encodeURIComponent(prevSession.id) + '/display', 'POST', {
          displayId: display.id,
          fps: mode.fps,
          maxBitrateMbps: mode.maxBitrateMbps,
          updateBitrate: true,
          showCursor: touchViewer && prefs.touch === 'touch',
        });
        prevSession.switching = switchReq.catch(() => {});
        try {
          await switchReq;
        } finally {
          if (prevSession.switching) prevSession.switching = null;
        }
        if (!isSelectionCurrent(generation) || getCurrent() !== prevSession) return;
        session.claimTab(display.id);
        prevSession.applyAudio?.();
        prevSession.sendRaw?.('request-keyframe');
        return;
      } catch {
        if (!isSelectionCurrent(generation)) return;
      }
    }
    session.stopSession();
    await session.connect();
  }

  function createDisplayConfigHandler(activeSession) {
    return async () => {
      if (getCurrent() !== activeSession) return;
      const gen = selectionGeneration;
      try {
        const status = await api('/api/status');
        if (getCurrent() !== activeSession || !isSelectionCurrent(gen)) return;
        host = status;
        const next = display ? status.displays.find((d) => d.id === display.id) : null;
        if (next) {
          await selectDisplay(next, false, beginSelection(), false);
        } else {
          const fallback = status.displays.find((d) => d.primary) || status.displays[0];
          if (fallback) {
            history.replaceState(null, '', '/display/' + encodeURIComponent(fallback.id));
            await selectDisplay(fallback, false, beginSelection(), false);
          } else {
            panels?.closePanel();
            session.stopSession();
            display = null;
            syncCursorBaked();
            displaySwitcher?.refresh();
            prefs = null;
            session.setSuppressAutoReconnect(true);
            overlay.showConnection(t('conn.noDisplay'), true);
            $('addVirtualButton').hidden = status.virtualDisplays === false;
          }
        }
      } catch (err) {
        if (getCurrent() === activeSession && isSelectionCurrent(gen)) {
          overlay.showConnection(t('conn.failed'), true, { context: 'Display refresh', error: err.detail || err.message || String(err) });
        }
      }
    };
  }

  session = initSession({
    touchViewer,
    getHost,
    getDisplay,
    getPrefs,
    refreshSound,
    scheduleHide,
    onFirstFrame: () => {
      if (!hasPlayedFirstFrame) {
        hasPlayedFirstFrame = true;
        initialHideUntil = performance.now() + 2800;
        reveal(2800);
      } else {
        scheduleHide();
      }
    },
    onDisplayChange: createDisplayConfigHandler,
    getInput: () => input,
    getTransfer: () => transfer,
    getOverlay: () => overlay,
    getCursorSync: () => cursorSync,
  });
  overlay = initOverlay({
    getHost,
    getPrefs,
    getPanels: () => panels,
    getTransfer: () => transfer,
    getCursorSync: () => cursorSync,
    session,
    reveal,
    load,
  });

  $('revealBar').onclick = (e) => {
    reveal();
    if (e?.detail > 0) restoreStageFocus($('revealBar'));
  };
  $('switchDirection').onclick = () => session.connect(true);
  $('keepDirection').onclick = () => overlay.showConnection(t('conn.kept'), true);
  $('reconnect').onclick = load;
  $('dataSaverButton').onclick = () => {
    if (overlay.hostUpdating || !display || !prefs) return;
    session.resetStartupRecovery();
    prefs.dataSaver = true;
    prefs.fps = streamMode(prefs).fps;
    save();
    refreshBadges();
    session.connect();
  };
  $('fallbackH264Button').onclick = () => {
    if (overlay.hostUpdating || !display || !prefs) return;
    session.resetStartupRecovery();
    session.resetHevcAutoFallback();
    prefs.codec = 'H264';
    save();
    refreshBadges();
    session.connect();
  };
  $('addVirtualButton').onclick = async () => {
    const button = $('addVirtualButton');
    button.disabled = true;
    const generation = beginSelection();
    try {
      const created = await api('/api/displays', 'POST', {
        ...viewerMatchTarget(host?.platform, { virtual: true }),
        clientId: getClientId(),
        ensureExtended: true,
        keepOnDisconnect: true,
      });
      await selectDisplay(created, true, generation, false);
    } catch (error) {
      if (!isSelectionCurrent(generation)) return;
      if (error.code === 'vdd-not-installed') overlay.showConnection(error.message, true);
      else overlay.showConnection(t('conn.failed'), true, { context: 'Add virtual display', error: error.detail || error.message || String(error) });
      button.hidden = false;
    } finally {
      button.disabled = false;
    }
  };
  toolbar.onpointerenter = () => clearTimeout(hideTimer);
  toolbar.onpointerleave = () => scheduleHide();
  toolbar.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && !panel.open) {
      e.preventDefault();
      stage.focus({ preventScroll: true });
      collapse();
    }
  });
  stage.addEventListener('pointerdown', () => {
    if (!toolbar.classList.contains('collapsed') && !panel.open) collapse();
  });

  const zoom = touchViewer ? createZoom(stage, video) : createDesktopView(stage, video, $('desktopExtent'), () => (
    display && display.width > 0 ? display.pixelWidth / display.width : 1
  ));
  if (zoom) zoom.onChange = syncZoomReadout;
  workspace = createMultiDisplayWorkspace({
    stage,
    canvas: workspaceCanvas,
    getHost,
    getPrefs,
    touchViewer,
    cursorSync,
    onStatusChange: syncZoomReadout,
    onInputFocusDisplay: (id) => cursorSync.setActiveDisplay(id),
    onCursorShape: (shape) => {
      stage.style.cursor = shape;
    },
  });

  // Client-side 25%–400% zoom toolbar controls (never modifies Windows host settings).
  const stepClientZoom = (delta) => {
    if (workspaceMode === 'all' && workspace?.enabled) {
      workspace.stepZoom(delta);
    } else if (!touchViewer && zoom?.stepZoom) {
      zoom.stepZoom(delta);
    } else if (touchViewer && zoom?.frame) {
      const center = { x: zoom.viewport.left + zoom.viewport.width / 2, y: zoom.viewport.top + zoom.viewport.height / 2 };
      zoom.zoomAt(Math.max(1, Math.min(4, zoom.scale + delta)), center);
    }
    syncZoomReadout();
    restoreStageFocus($('zoomControls'));
  };
  const resetClientZoom = () => {
    if (workspaceMode === 'all' && workspace?.enabled) {
      const nextMode = workspace.viewState.mode === 'fit' ? 'actual' : 'fit';
      workspace.setZoomMode(nextMode);
    } else if (!touchViewer && zoom) {
      const nextMode = zoom.viewMode === 'fit' ? 'actual' : 'fit';
      if (prefs) { prefs.view = nextMode; save(); }
      zoom.setViewMode(nextMode);
    } else if (touchViewer && zoom?.viewport) {
      const center = { x: zoom.viewport.left + zoom.viewport.width / 2, y: zoom.viewport.top + zoom.viewport.height / 2 };
      zoom.zoomAt(1, center);
    }
    syncZoomReadout();
    restoreStageFocus($('zoomLevelBtn'));
  };
  if ($('zoomOutBtn')) $('zoomOutBtn').onclick = () => stepClientZoom(-0.25);
  if ($('zoomInBtn')) $('zoomInBtn').onclick = () => stepClientZoom(0.25);
  if ($('zoomLevelBtn')) $('zoomLevelBtn').onclick = resetClientZoom;
  if ($('workspaceAllBtn')) {
    $('workspaceAllBtn').onclick = () => {
      if (workspaceMode === 'all') {
        const fallback = host?.displays?.find((d) => d.primary) || host?.displays?.[0];
        if (fallback) selectDisplay(fallback, true);
      } else {
        void enterAllDisplaysWorkspace();
      }
    };
  }

  // Route multi-display workspace pointer/wheel/pan/keyboard events cleanly when workspaceMode === 'all'.
  let wsPanActive = false;
  let wsPanLastX = 0;
  let wsPanLastY = 0;
  stage.addEventListener('mousedown', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    if (event.button === 1 && event.altKey) {
      wsPanActive = true;
      wsPanLastX = event.clientX;
      wsPanLastY = event.clientY;
      event.preventDefault();
      event.stopImmediatePropagation();
      return;
    }
    event.preventDefault();
    event.stopImmediatePropagation();
    stage.focus({ preventScroll: true });
    workspace.routePointerEvent('down', event.clientX, event.clientY, {
      button: event.button,
      buttons: event.buttons,
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true });
  window.addEventListener('mousemove', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    if (wsPanActive) {
      workspace.panBy(event.clientX - wsPanLastX, event.clientY - wsPanLastY);
      wsPanLastX = event.clientX;
      wsPanLastY = event.clientY;
      return;
    }
    if (!event.buttons && !stage.contains(event.target)) return;
    workspace.routePointerEvent('move', event.clientX, event.clientY, {
      button: 0,
      buttons: event.buttons,
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true });
  window.addEventListener('mouseup', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    if (wsPanActive) {
      wsPanActive = false;
      return;
    }
    workspace.routePointerEvent('up', event.clientX, event.clientY, {
      button: event.button,
      buttons: event.buttons,
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true });
  stage.addEventListener('wheel', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (event.ctrlKey && event.altKey) {
      stepClientZoom(event.deltaY < 0 ? 0.15 : -0.15);
      return;
    }
    const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? stage.clientHeight : 1;
    workspace.routePointerEvent('wheel', event.clientX, event.clientY, {
      dx: event.deltaX * unit,
      dy: event.deltaY * unit,
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true, passive: false });
  stage.addEventListener('keydown', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    if (!event.code || event.code === 'Unidentified') return;
    event.preventDefault();
    event.stopImmediatePropagation();
    workspace.routeKeyOrTextEvent({
      type: 'key',
      action: 'down',
      code: event.code,
      repeat: Boolean(event.repeat),
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true });
  stage.addEventListener('keyup', (event) => {
    if (workspaceMode !== 'all' || !workspace?.enabled) return;
    if (!event.code || event.code === 'Unidentified') return;
    event.preventDefault();
    event.stopImmediatePropagation();
    workspace.routeKeyOrTextEvent({
      type: 'key',
      action: 'up',
      code: event.code,
      repeat: false,
      modifiers: (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0),
    });
  }, { capture: true });
  transfer = installTransfer({
    stage,
    zoom,
    getCurrent,
    getDisplay,
    getHostName: () => host?.name || 'host',
    restoreStageFocus,
  });
  input = installInput({
    zoom,
    touchViewer,
    stage,
    touchCursor: $('touchCursor'),
    softKeyboard: $('softKeyboard'),
    mode: () => (inputSettings.mode === 'rdp' ? 'direct' : 'mouse'),
    getHost,
    getDisplay,
    getInputSettings,
    getCursorSync: () => cursorSync,
    onPointerType: (pt) => {
      if (!inputSettings.autoDetectDevice) return;
      const next = resolveModeForPointer(pt, inputSettings.mode, true);
      if (next !== inputSettings.mode) {
        inputSettings = { ...inputSettings, mode: next };
        if (prefs) prefs.touch = next === 'rdp' ? 'direct' : 'mouse';
        syncOpModeUi();
      }
    },
    getSwapCtrlCmd,
    send: (data) => getCurrent()?.sendInput(data) ?? false,
    cancelPending: () => getCurrent()?.sendInput.cancelPending?.(),
    onBeforePaste: async (...args) => {
      if (inputSettings.clipboardPolicy !== 'bidirectional') return false;
      return transfer.syncClipboardBeforePaste(...args);
    },
    onRemoteClipboardAction: () => {
      if (inputSettings.clipboardPolicy === 'disabled') return;
      transfer.noteRemoteClipboardAction?.();
    },
  });
  if ($('opModeBtn')) {
    $('opModeBtn').onclick = () => {
      const order = ['rdp', 'teamviewer', 'desktop'];
      const next = order[(order.indexOf(inputSettings.mode) + 1) % order.length];
      updateInputSettings({ mode: next });
      transfer?.showToast?.(`Mode: ${next === 'rdp' ? 'RDP (Absolute Touch)' : next === 'teamviewer' ? 'TeamViewer (Relative Touch)' : 'Desktop Native'}`, 2200);
      restoreStageFocus($('opModeBtn'));
    };
  }
  if ($('captureToggleBtn')) {
    $('captureToggleBtn').onclick = () => {
      setCaptureMode(!captureActive);
      restoreStageFocus($('captureToggleBtn'));
    };
  }
  window.addEventListener('keydown', (e) => {
    if (captureActive && matchesHotkeyEvent(e, inputSettings.releaseCaptureHotkey)) {
      e.preventDefault();
      e.stopImmediatePropagation();
      setCaptureMode(false);
    }
  }, { capture: true });
  window.addEventListener('blur', () => {
    if (captureActive) setCaptureMode(false);
    workspace?.releaseAllInputs?.();
  });
  document.addEventListener('visibilitychange', () => {
    if (document.hidden && captureActive) setCaptureMode(false);
  });

  // Floating quick-action toolbar (L/M/R, Scroll, Keyboard, Pan, Win, Alt+Tab, Esc, Hide, Drag).
  const floatingToolbar = $('floatingToolbar');
  if (floatingToolbar) {
    for (const btn of floatingToolbar.querySelectorAll('[data-ft]')) {
      btn.onclick = () => {
        const act = btn.dataset.ft;
        if (act === 'left') { input?.mouseButtonDown(0); input?.mouseButtonUp(0); }
        else if (act === 'middle') { input?.mouseButtonDown(1); input?.mouseButtonUp(1); }
        else if (act === 'right') { input?.mouseButtonDown(2); input?.mouseButtonUp(2); }
        else if (act === 'scroll-up') input?.scroll(0, -120);
        else if (act === 'scroll-down') input?.scroll(0, 120);
        else if (act === 'keyboard') input?.openSoftKeyboard?.();
        else if (act === 'pan') { panToolActive = !panToolActive; syncFloatingToolbarUi(); }
        else if (act === 'win') input?.keyTap?.('MetaLeft');
        else if (act === 'alttab') input?.keyCombo?.('AltLeft', 'Tab');
        else if (act === 'esc') input?.keyTap?.('Escape');
        else if (act === 'hide') updateInputSettings({ toolbarVisible: false });
        restoreStageFocus(btn);
      };
    }
    const dragHandle = $('ftDragHandle');
    if (dragHandle) {
      let drag = null;
      dragHandle.addEventListener('pointerdown', (e) => {
        const r = floatingToolbar.getBoundingClientRect();
        drag = { id: e.pointerId, dx: e.clientX - r.left, dy: e.clientY - r.top };
        try { dragHandle.setPointerCapture?.(e.pointerId); } catch {}
        e.preventDefault();
      });
      dragHandle.addEventListener('pointermove', (e) => {
        if (!drag || e.pointerId !== drag.id) return;
        const x = Math.max(4, Math.min(window.innerWidth - 60, e.clientX - drag.dx));
        const y = Math.max(4, Math.min(window.innerHeight - 40, e.clientY - drag.dy));
        floatingToolbar.style.left = `${x}px`;
        floatingToolbar.style.top = `${y}px`;
        floatingToolbar.style.right = 'auto';
        floatingToolbar.style.bottom = 'auto';
      });
      const endDrag = (e) => {
        if (!drag || e.pointerId !== drag.id) return;
        const r = floatingToolbar.getBoundingClientRect();
        drag = null;
        updateInputSettings({ toolbarX: Math.round(r.left), toolbarY: Math.round(r.top) });
      };
      dragHandle.addEventListener('pointerup', endDrag);
      dragHandle.addEventListener('pointercancel', endDrag);
    }
  }
  syncOpModeUi();
  syncFloatingToolbarUi();
  panels = installPanels({
    panel,
    toolbar,
    zoom,
    touchViewer,
    input,
    getHost,
    setHost: (next) => {
      host = next;
      displaySwitcher?.refresh();
      syncWorkspaceAllButton();
    },
    getDisplay,
    setDisplay,
    getPrefs,
    getWorkspaceMode,
    getWorkspaceArrangement,
    setWorkspaceArrangement,
    enterAllDisplaysWorkspace,
    getAutoExtend,
    setAutoExtend,
    getInputSettings,
    updateInputSettings,
    setCaptureMode,
    setClientZoom: (val) => {
      if (workspaceMode === 'all' && workspace?.enabled) workspace.setZoomMode('custom', val);
      else zoom?.setZoomScale?.(val);
      syncZoomReadout();
    },
    resetClientZoom,
    getSwapCtrlCmd,
    setSwapCtrlCmd,
    getCurrent,
    save,
    streamMode,
    codecName,
    selectDisplay,
    beginSelection,
    getSelectionGeneration,
    isSelectionCurrent,
    connect: session.connect,
    load,
    refreshBadges,
    refreshHud: overlay.refreshHud,
    subscribeRtcStats: overlay.subscribeRtcStats,
    getLatestRtcStats: overlay.getLatestRtcStats,
    scheduleHide,
    clearHideTimer: () => clearTimeout(hideTimer),
    onHostUpdate: overlay.receiveHostUpdate,
    onCodecChange: session.resetHevcAutoFallback,
    showToast: (msg, ms) => transfer.showToast(msg, ms),
    restoreStageFocus,
  });
  displaySwitcher = installDisplaySwitcher({
    toolbar,
    container: $('displaySwitcher'),
    items: $('displaySwitcherItems'),
    moreButton: $('displayMoreButton'),
    getHost,
    getDisplay,
    phoneViewer,
    onSelectDisplay: (nextDisplay) => selectDisplay(nextDisplay, true),
    onOpenPanel: (trigger) => panels.openDisplayPanel(trigger),
    onClosePanel: () => panels.closePanel(),
    restoreStageFocus,
    getMoreLabel: () => t('toolbar.displayTitle'),
  });
  ({ refreshTouchMode } = installMobileUI({
    touchViewer,
    zoom,
    input,
    getHost,
    getPrefs,
    save,
    onTouchModeChange: (touch) => {
      inputSettings = saveInputSettings({ ...inputSettings, mode: touch === 'direct' ? 'rdp' : 'teamviewer' });
      syncOpModeUi();
      syncFloatingToolbarUi();
      input?.releaseAll?.();
      input?.syncCursor?.();
    },
    closePanel: panels.closePanel,
    restoreStageFocus,
  }));

  window.addEventListener('popstate', load);
  window.addEventListener('pagehide', () => {
    beginSelection();
    workspace?.disable({ pageExit: true });
    session.retireOnPageHide();
  });
  window.addEventListener('pageshow', (event) => {
    if (event.persisted) load();
  });
  onLanguageChange(() => {
    if (display) {
      setLabel('displayButton', display.name);
      $('displayButton').title = t('toolbar.displayTitle');
    }
    displaySwitcher?.refresh();
    refreshBadges();
    if (prefs) refreshSound();
    refreshPin();
    const activeFS = Boolean(document.fullscreenElement);
    setLabel('full', activeFS ? t('toolbar.exitFullscreen') : t('toolbar.fullscreen'));
    if (panel.open) panels.closePanel();
  });
  load();
}
