import { api } from './api.js';
import { copyTextToClipboard } from './clipboard-data.js';
import { t } from './i18n.js';
import { canSwapCtrlCmd } from './input.js';

export function formatNetworkPath(path) {
  if (!path) return '';
  if (path === 'direct') return 'Tailscale Direct';
  if (path === 'lan') return 'LAN Direct';
  if (path.startsWith('relay:')) {
    const region = path.slice(6).trim();
    return region ? 'DERP Relay (' + region + ')' : 'DERP Relay';
  }
  return path;
}

export function formatPipelineEstimateMs({ encodeMs = null, rttMs = null, jitterMs = null, decodeMs = null } = {}) {
  const parts = [];
  let sum = 0;
  if (Number.isFinite(encodeMs) && encodeMs >= 0) { sum += encodeMs; parts.push(`enc ${encodeMs.toFixed(1)}`); }
  if (Number.isFinite(rttMs) && rttMs >= 0) { const oneWay = rttMs / 2; sum += oneWay; parts.push(`rtt/2 ${oneWay.toFixed(1)}`); }
  if (Number.isFinite(jitterMs) && jitterMs >= 0) { sum += jitterMs; parts.push(`jb ${jitterMs.toFixed(1)}`); }
  if (Number.isFinite(decodeMs) && decodeMs >= 0) { sum += decodeMs; parts.push(`dec ${decodeMs.toFixed(1)}`); }
  if (!parts.length) return '';
  return `~${sum.toFixed(1)} ms partial (${parts.join(' + ')}; excl. display scanout)`;
}

export function el(tag, text, css) {
  const n = document.createElement(tag);
  if (text) n.textContent = text;
  if (css) n.className = css;
  return n;
}

export function segmentedField(parent, label, choices, selected, onChange) {
  const row = el('div', null, 'field');
  const group = el('div', null, 'segmented');
  group.setAttribute('role', 'group');
  group.setAttribute('aria-label', label);
  const buttons = [];
  for (const [value, title] of choices) {
    const button = el('button', title);
    button.type = 'button';
    button.setAttribute('aria-pressed', String(value === selected));
    button.onclick = () => {
      for (const item of buttons) item.setAttribute('aria-pressed', String(item === button));
      onChange(value);
    };
    buttons.push(button);
    group.append(button);
  }
  row.append(el('span', label), group);
  parent.append(row);
  return row;
}

function selectField(parent, label, choices, selected, onChange) {
  const row = el('label', null, 'field');
  const select = el('select');
  for (const [value, title] of choices) select.add(new Option(title, value));
  select.value = selected;
  select.onchange = () => onChange(select.value);
  row.append(el('span', label), select);
  parent.append(row);
  return row;
}

export function renderStreamPanel({
  panel,
  content,
  touchViewer,
  input,
  getHost,
  getDisplay,
  getPrefs,
  getSwapCtrlCmd,
  setSwapCtrlCmd,
  getCurrent,
  save,
  codecName,
  preference,
  setDataSaver,
  refreshHud,
  subscribeRtcStats,
  getLatestRtcStats,
  closePanel,
  showToast,
}) {
  const prefs = getPrefs();
  const modeRow = segmentedField(
    content,
    t('panel.streamMode'),
    [
      ['auto', t('panel.auto')],
      ['saver', t('panel.dataSaver')],
    ],
    prefs.dataSaver ? 'saver' : 'auto',
    (value) => setDataSaver(value === 'saver'),
  );
  const modeButtons = [...modeRow.querySelectorAll('.segmented button')];
  const syncDataSaverUi = (isSaver) => {
    if (modeButtons[0]) modeButtons[0].setAttribute('aria-pressed', String(!isSaver));
    if (modeButtons[1]) modeButtons[1].setAttribute('aria-pressed', String(Boolean(isSaver)));
  };
  content.append(el('p', t('panel.streamModeDesc'), 'sub'));
  segmentedField(
    content,
    'Performance Profile',
    [
      ['low-latency', 'Low Latency'],
      ['balanced', 'Balanced'],
      ['quality', 'Quality'],
    ],
    prefs.profile || 'balanced',
    (v) => preference('profile', v),
  );
  segmentedField(
    content,
    'Target FPS',
    [
      ['0', 'Auto'],
      ['30', '30'],
      ['60', '60'],
      ['90', '90'],
      ['120', '120'],
    ],
    String(prefs.fpsPref ?? 0),
    (v) => preference('fpsPref', Number(v)),
  );
  segmentedField(
    content,
    t('panel.statsHud'),
    [
      ['off', t('panel.off')],
      ['on', t('panel.on')],
    ],
    prefs.hud ? 'on' : 'off',
    (v) => {
      const currentPrefs = getPrefs();
      if (!currentPrefs) return;
      currentPrefs.hud = v === 'on';
      save();
      refreshHud();
    },
  );
  if (getHost()?.platform === 'windows') {
    const cadBtn = el('button', t('panel.sendCad'), 'panelActionBtn');
    cadBtn.type = 'button';
    cadBtn.onclick = () => {
      input?.sendSas?.();
      closePanel();
    };
    content.append(cadBtn);
  }
  const details = el('details');
  const summary = el('summary', t('panel.advanced'));
  details.append(summary);
  const browserCodecs = window.RTCRtpReceiver?.getCapabilities?.('video')?.codecs;
  const supported = (getHost().codecs || []).filter(
    (c) => !browserCodecs || browserCodecs.some((b) => codecName(b.mimeType) === codecName(c)),
  );
  const codecRow = selectField(
    details,
    t('panel.codec'),
    [['auto', t('panel.automatic')], ...supported.map((c) => [c, c])],
    prefs.codec,
    (v) => preference('codec', v),
  );
  const codecSelect = codecRow.querySelector('select');
  if (getDisplay()?.hdr === true) {
    segmentedField(details, t('panel.hdr'), [['off', t('panel.off')], ['on', t('panel.on')]],
      prefs.hdr ? 'on' : 'off', (v) => preference('hdr', v === 'on'));
  }
  if (canSwapCtrlCmd(getHost()?.platform, touchViewer)) {
    segmentedField(details, t('panel.swapCtrlCmd'), [['off', t('panel.off')], ['on', t('panel.on')]],
      getSwapCtrlCmd?.() ? 'on' : 'off', (v) => setSwapCtrlCmd?.(v === 'on'));
  }
  const readings = el('dl', null, 'readings');
  function reading(label) {
    const value = el('dd', 'Waiting for media…');
    readings.append(el('dt', label), value);
    return value;
  }
  const sender = reading('Host Capture & Encode');
  const receiver = reading('Client Receive / Decode / Render');
  const latencyRow = reading('Latency Breakdown (RTT != E2E)');
  const lossRow = reading('Drops & Bitrate');
  const network = reading('Connection Path');
  const memoryRow = reading('Memory (Host / Client)');
  const relayFixRow = el('dd', null, 'relay-fix-row');
  relayFixRow.hidden = true;
  const relayFixBtn = el('button', t('panel.relayFixAction'), 'relay-fix-btn');
  relayFixBtn.type = 'button';
  let relayCopyTimer = null;
  let stopStats = null;
  let previousSession, previousSender, previousReceiver, samplingSender;
  let lastNetworkPath = '';
  let lastRttText = '';
  let lastMbpsText = '';
  let lastEncodeMs = null;
  let lastDecodeMs = null;
  let lastJitterMs = null;
  let lastRttMs = null;
  let lastHostRam = '';
  let renderFpsValue = null;
  let renderFramesCount = 0;
  let renderWinStart = performance.now();
  let renderCbHandle = 0;
  const screenEl = typeof document !== 'undefined' ? document.getElementById('screen') : null;
  const stopRenderCounter = () => {
    if (renderCbHandle && screenEl?.cancelVideoFrameCallback) {
      try { screenEl.cancelVideoFrameCallback(renderCbHandle); } catch {}
    }
    renderCbHandle = 0;
  };
  const startRenderCounter = () => {
    if (renderCbHandle || !screenEl?.requestVideoFrameCallback) return;
    renderWinStart = performance.now();
    renderFramesCount = 0;
    const tick = (now) => {
      renderCbHandle = 0;
      if (!details.open || !details.isConnected) return;
      renderFramesCount++;
      const dt = (now - renderWinStart) / 1000;
      if (dt >= 0.5) {
        renderFpsValue = Math.round(renderFramesCount / dt);
        renderWinStart = now;
        renderFramesCount = 0;
      }
      renderCbHandle = screenEl.requestVideoFrameCallback(tick);
    };
    renderCbHandle = screenEl.requestVideoFrameCallback(tick);
  };
  const updateLatencySummary = () => {
    const est = formatPipelineEstimateMs({
      encodeMs: lastEncodeMs,
      rttMs: lastRttMs,
      jitterMs: lastJitterMs,
      decodeMs: lastDecodeMs,
    });
    const rttPart = Number.isFinite(lastRttMs) ? `RTT ${lastRttMs.toFixed(1)} ms` : 'RTT —';
    const jbPart = Number.isFinite(lastJitterMs) ? `JB ${lastJitterMs.toFixed(1)} ms` : '';
    latencyRow.textContent = join(rttPart, jbPart, est) || 'Waiting for timing…';
  };
  const readAndroidMemSummary = () => {
    try {
      const bridge = window.TailRemoteExtendAndroid;
      if (bridge?.getDeviceMemoryJson) {
        const info = JSON.parse(bridge.getDeviceMemoryJson());
        if (info && Number.isFinite(info.appTotalPssMB)) {
          return `Android PSS ${info.appTotalPssMB.toFixed(1)} MB (incl. WebView where reported)`;
        }
      }
    } catch {}
    return '';
  };
  const updateMemorySummary = () => {
    memoryRow.textContent = join(lastHostRam, readAndroidMemSummary()) || 'Waiting for telemetry…';
  };

  relayFixBtn.onclick = async () => {
    const path = formatNetworkPath(lastNetworkPath) || 'DERP';
    const detail = lastRttText ? ' (' + lastRttText + ')' : '';
    const host = getHost().name || 'this host';
    const prompt = t('panel.relayFixPrompt', { path, detail, host });
    await copyTextToClipboard(prompt);
    relayFixBtn.textContent = t('panel.relayFixCopied');
    clearTimeout(relayCopyTimer);
    relayCopyTimer = setTimeout(() => {
      relayCopyTimer = null;
      relayFixBtn.textContent = t('panel.relayFixAction');
    }, 1800);
  };
  relayFixRow.append(relayFixBtn);
  readings.append(relayFixRow);
  details.append(readings);
  content.append(details);

  const wakeablePeers = getHost()?.wakeablePeers;
  if (Array.isArray(wakeablePeers) && wakeablePeers.length > 0) {
    const wolSection = el('div', null, 'wolSection');
    wolSection.append(el('div', t('wol.section'), 'wolTitle'));
    const wolList = el('div', null, 'wolList');
    const formatLastSeen = (raw) => {
      if (!raw || typeof raw !== 'string') return '';
      const ts = Date.parse(raw);
      if (!Number.isFinite(ts) || new Date(ts).getUTCFullYear() < 2000) return '';
      const elapsed = Math.max(0, Math.floor((Date.now() - ts) / 1000));
      if (elapsed < 60) return t('time.justNow');
      if (elapsed < 3600) return t('time.minAgo', { n: Math.floor(elapsed / 60) });
      if (elapsed < 86400) return t('time.hourAgo', { n: Math.floor(elapsed / 3600) });
      return t('time.dayAgo', { n: Math.floor(elapsed / 86400) });
    };
    for (const peer of wakeablePeers) {
      if (!peer?.mac) continue;
      const row = el('div', null, 'wolRow');
      const info = el('div', null, 'wolInfo');
      const rel = formatLastSeen(peer.lastSeen);
      const meta = rel ? `${t('wol.offline')} · ${rel}` : t('wol.offline');
      info.append(el('span', peer.name || peer.mac, 'wolName'), el('span', meta, 'wolMeta'));
      const btn = el('button', t('wol.wake'), 'wolBtn');
      btn.type = 'button';
      btn.onclick = async () => {
        btn.disabled = true;
        try {
          const payload = { mac: peer.mac };
          if (peer.broadcast) payload.broadcast = peer.broadcast;
          const res = await api('/api/wake', 'POST', payload);
          const via = res?.via || getHost()?.name || '';
          if (showToast) showToast(t('wol.sentVia', { host: via }), 4000);
        } catch (error) {
          if (showToast) showToast(error?.message || t('wol.failed'), 5000);
        } finally {
          btn.disabled = false;
        }
      };
      row.append(info, btn);
      wolList.append(row);
    }
    if (wolList.childElementCount > 0) {
      wolSection.append(wolList);
      content.append(wolSection);
    }
  }

  const join = (...values) => values.filter(Boolean).join(' · ');
  const renderNetwork = () => {
    network.textContent = join(formatNetworkPath(lastNetworkPath), lastRttText, lastMbpsText) || 'Waiting for network…';
    relayFixRow.hidden = !lastNetworkPath.startsWith('relay:');
  };
  const isVisible = (session) =>
    document.visibilityState === 'visible' &&
    session === getCurrent() &&
    panel.open &&
    details.open &&
    details.isConnected;

  function mediaReadout(record, implementation, efficient, timeKey, frameKey, previous) {
    const count = record[frameKey] - (previous?.[frameKey] ?? 0);
    const seconds = record[timeKey] - (previous?.[timeKey] ?? 0);
    return join(
      record[implementation],
      record[efficient] === true && 'HW',
      record.frameWidth && record.frameHeight && record.frameWidth + ' × ' + record.frameHeight,
      Number.isFinite(record.framesPerSecond) && Math.round(record.framesPerSecond) + ' fps',
      count > 0 && seconds >= 0 && `${((seconds * 1000) / count).toFixed(1)} ms/f`,
    );
  }
  async function readSender(session) {
    if (samplingSender || !session?.id || !isVisible(session)) return;
    samplingSender = true;
    try {
      const record = await api('/api/sessions/' + encodeURIComponent(session.id) + '/stats');
      if (!isVisible(session)) return;
      const encCount = record.framesEncoded - (previousSender?.framesEncoded ?? 0);
      const encSec = record.totalEncodeTime - (previousSender?.totalEncodeTime ?? 0);
      if (encCount > 0 && encSec >= 0) {
        lastEncodeMs = (encSec * 1000) / encCount;
      }
      const capFps = Number.isFinite(record.captureFpsActual) ? Math.round(record.captureFpsActual) : null;
      const encFps = Number.isFinite(record.encodeFpsActual) ? Math.round(record.encodeFpsActual) : null;
      sender.textContent = join(
        record.captureMode && String(record.captureMode).toUpperCase(),
        capFps !== null && `cap ${capFps} fps${record.staticThrottled ? ' (static)' : ''}`,
        encFps !== null && `enc ${encFps} fps`,
        record.encoderImplementation,
        record.powerEfficientEncoder === true ? 'HW' : (record.encoderImplementation ? 'SW' : ''),
        record.frameWidth && record.frameHeight && `${record.frameWidth} × ${record.frameHeight}`,
        Number.isFinite(lastEncodeMs) && `${lastEncodeMs.toFixed(1)} ms/f`,
        record.framesDroppedStale > 0 && `stale-drop ${record.framesDroppedStale}`,
      ) || 'Waiting for encoder…';
      if (Number.isFinite(record.hostProcessRamMB) && record.hostProcessRamMB > 0) {
        const vram = Number.isFinite(record.hostGpuVramMB) && record.hostGpuVramMB > 0
          ? ` / VRAM ${record.hostGpuVramMB.toFixed(0)} MB`
          : '';
        lastHostRam = `Host RAM ${record.hostProcessRamMB.toFixed(0)} MB${vram}`;
      }
      lastNetworkPath = record.networkPath || (getHost()?.direct ? 'lan' : '');
      renderNetwork();
      updateLatencySummary();
      updateMemorySummary();
      previousSender = record;
    } catch (error) {
      if (isVisible(session)) sender.textContent = error?.message || String(error);
    } finally {
      samplingSender = false;
    }
  }
  function applyReceiverReport(session, report) {
    if (session !== getCurrent() || !panel.open || !details.isConnected || !report) return;
    const inbound = [...report.values()].find(
      (r) => r.type === 'inbound-rtp' && r.kind === 'video',
    );
    if (!inbound) return;
    const codec = report.get(inbound.codecId)?.mimeType?.split('/')[1];
    if (codec && getPrefs()?.codec === 'auto')
      codecSelect.options[0].text = t('panel.automaticCodec', { codec });
    if (!details.open) return;
    const pair = report.get(report.get(inbound.transportId)?.selectedCandidatePairId);
    const dt = previousReceiver ? (inbound.timestamp - previousReceiver.timestamp) / 1000 : 0;
    const bits = (inbound.bytesReceived - previousReceiver?.bytesReceived) * 8;
    const dRxFrames = previousReceiver ? Math.max(0, (inbound.framesReceived ?? 0) - (previousReceiver.framesReceived ?? 0)) : 0;
    const dDecFrames = previousReceiver ? Math.max(0, (inbound.framesDecoded ?? 0) - (previousReceiver.framesDecoded ?? 0)) : 0;
    const dDecSec = previousReceiver ? Math.max(0, (inbound.totalDecodeTime ?? 0) - (previousReceiver.totalDecodeTime ?? 0)) : 0;
    const dJbSec = previousReceiver ? Math.max(0, (inbound.jitterBufferDelay ?? 0) - (previousReceiver.jitterBufferDelay ?? 0)) : 0;
    const dJbCnt = previousReceiver ? Math.max(0, (inbound.jitterBufferEmittedCount ?? 0) - (previousReceiver.jitterBufferEmittedCount ?? 0)) : 0;
    const dPktsRecv = previousReceiver ? Math.max(0, (inbound.packetsReceived ?? 0) - (previousReceiver.packetsReceived ?? 0)) : 0;
    const dPktsLost = previousReceiver ? Math.max(0, (inbound.packetsLost ?? 0) - (previousReceiver.packetsLost ?? 0)) : 0;
    const rxFps = dt > 0 ? Math.round(dRxFrames / dt) : null;
    const decFps = Number.isFinite(inbound.framesPerSecond) ? Math.round(inbound.framesPerSecond) : (dt > 0 ? Math.round(dDecFrames / dt) : null);
    if (dDecFrames > 0 && dDecSec >= 0) lastDecodeMs = (dDecSec * 1000) / dDecFrames;
    if (dJbCnt > 0 && dJbSec >= 0) lastJitterMs = (dJbSec * 1000) / dJbCnt;
    lastRttMs = Number.isFinite(pair?.currentRoundTripTime) ? pair.currentRoundTripTime * 1000 : null;
    const lossPct = (dPktsRecv + dPktsLost) > 0 ? (dPktsLost * 100) / (dPktsRecv + dPktsLost) : 0;
    const totalDecAndDrop = (inbound.framesDecoded ?? 0) + (inbound.framesDropped ?? 0);
    const dropPct = totalDecAndDrop > 0 ? ((inbound.framesDropped ?? 0) * 100) / totalDecAndDrop : 0;
    receiver.textContent = join(
      codec && codec.toUpperCase(),
      inbound.decoderImplementation,
      inbound.powerEfficientDecoder === true ? 'HW' : (inbound.decoderImplementation ? 'SW' : ''),
      rxFps !== null && `rx ${rxFps}`,
      decFps !== null && `dec ${decFps}`,
      renderFpsValue !== null && `ren ${renderFpsValue} fps`,
      Number.isFinite(lastDecodeMs) && `${lastDecodeMs.toFixed(1)} ms/f`,
    );
    lastMbpsText = dt > 0 && bits >= 0 ? (bits / 1e6 / dt).toFixed(1) + ' Mbps' : '';
    const targetMbps = previousSender?.targetBitrate ? `target ${(previousSender.targetBitrate / 1e6).toFixed(1)} Mbps` : '';
    lossRow.textContent = join(
      lastMbpsText,
      targetMbps,
      `loss ${lossPct.toFixed(1)}%`,
      `drop ${dropPct.toFixed(1)}% (${inbound.framesDropped ?? 0})`,
    );
    lastRttText = Number.isFinite(lastRttMs) ? `RTT ${Math.round(lastRttMs)} ms` : '';
    renderNetwork();
    updateLatencySummary();
    updateMemorySummary();
    previousReceiver = inbound;
  }
  const resetSessionStats = (session) => {
    if (session === previousSession) return;
    previousSession = session;
    previousReceiver = previousSender = null;
    lastNetworkPath = lastRttText = lastMbpsText = '';
  };
  const onStatsTick = (session, report, error) => {
    if (!session?.id || !isVisible(session)) return;
    resetSessionStats(session);
    if (error) receiver.textContent = error?.message || String(error);
    else if (report) applyReceiverReport(session, report);
    void readSender(session);
  };
  details.ontoggle = () => {
    stopStats?.();
    stopStats = null;
    stopRenderCounter();
    if (!details.open) return;
    startRenderCounter();
    const session = getCurrent();
    if (session?.id && isVisible(session)) {
      resetSessionStats(session);
      const cached = getLatestRtcStats?.(session);
      if (cached) applyReceiverReport(session, cached);
      void readSender(session);
    }
    if (subscribeRtcStats) {
      stopStats = subscribeRtcStats(onStatsTick);
    }
  };
  const current = getCurrent();
  if (current) {
    const cached = getLatestRtcStats?.(current);
    if (cached) applyReceiverReport(current, cached);
    else current.pc.getStats().then((report) => applyReceiverReport(current, report)).catch((error) => {
      if (current === getCurrent() && panel.open && details.isConnected) receiver.textContent = error.message;
    });
  }

  return {
    syncDataSaverUi,
    dispose() {
      stopStats?.();
      stopStats = null;
      stopRenderCounter();
      clearTimeout(relayCopyTimer);
      relayCopyTimer = null;
    },
  };
}
