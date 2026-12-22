// Multi-display workspace layout, 25%–400% client-side zoom/pan transform,
// and exact inverse coordinate projection (including letterbox, negative desktop
// coordinates, mixed resolutions, DPI, and 0/90/180/270° rotation).

export const MIN_ZOOM_SCALE = 0.25;
export const MAX_ZOOM_SCALE = 4.0;
export const ZOOM_PRESETS = [0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0];

export function clamp(value, min, max) {
  if (!Number.isFinite(value)) return min;
  return Math.max(min, Math.min(max, value));
}

export function normalizeRotation(deg) {
  const raw = Number(deg) || 0;
  const mod = ((Math.round(raw / 90) * 90) % 360 + 360) % 360;
  return mod === 90 || mod === 180 || mod === 270 ? mod : 0;
}

function displayPixelSize(display) {
  const rawW = Math.max(1, Math.round(Number(display?.pixelWidth || display?.width) || 1920));
  const rawH = Math.max(1, Math.round(Number(display?.pixelHeight || display?.height) || 1080));
  return { width: rawW, height: rawH };
}

/**
 * Computes workspace bounding box and positioned tiles for 1..N displays.
 *
 * Supported arrangements:
 * - 'horizontal': Side-by-side (e.g. two 1920x1080 -> 3840x1080 / 32:9), vertically centered.
 * - 'vertical': Top-to-bottom (e.g. two 1920x1080 -> 1920x2160), horizontally centered.
 * - 'actual': True Windows virtual desktop topology using (x, y, pixelWidth, pixelHeight),
 *             shifted so minX/minY become (0, 0) while preserving negative coordinate offsets.
 * - 'custom': Uses customOffsets[display.id] = { x, y } with fallback to horizontal placement.
 */
export function computeWorkspaceLayout(displays, options = {}) {
  const list = Array.isArray(displays) ? displays.filter(Boolean) : [];
  if (!list.length) {
    return { arrangement: options.arrangement || 'horizontal', width: 0, height: 0, originX: 0, originY: 0, tiles: [] };
  }

  const arrangement = ['horizontal', 'vertical', 'actual', 'custom'].includes(options.arrangement)
    ? options.arrangement
    : 'horizontal';
  const customOffsets = options.customOffsets && typeof options.customOffsets === 'object'
    ? options.customOffsets
    : {};
  const gap = Math.max(0, Number(options.gap) || 0);

  const rawTiles = list.map((d, index) => {
    const { width, height } = displayPixelSize(d);
    const rotation = normalizeRotation(d.rotation);
    return {
      id: String(d.id ?? index),
      display: d,
      pixelWidth: width,
      pixelHeight: height,
      width,
      height,
      rotation,
      dpi: Number(d.dpi) || 96,
      sourceX: Number.isFinite(Number(d.x)) ? Number(d.x) : null,
      sourceY: Number.isFinite(Number(d.y)) ? Number(d.y) : null,
      x: 0,
      y: 0,
    };
  });

  if (arrangement === 'horizontal') {
    const maxH = rawTiles.reduce((m, t) => Math.max(m, t.height), 0);
    let cursorX = 0;
    for (const tile of rawTiles) {
      tile.x = cursorX;
      tile.y = Math.round((maxH - tile.height) / 2);
      cursorX += tile.width + gap;
    }
    const totalW = Math.max(0, cursorX - gap);
    return { arrangement, width: totalW, height: maxH, originX: 0, originY: 0, tiles: rawTiles };
  }

  if (arrangement === 'vertical') {
    const maxW = rawTiles.reduce((m, t) => Math.max(m, t.width), 0);
    let cursorY = 0;
    for (const tile of rawTiles) {
      tile.x = Math.round((maxW - tile.width) / 2);
      tile.y = cursorY;
      cursorY += tile.height + gap;
    }
    const totalH = Math.max(0, cursorY - gap);
    return { arrangement, width: maxW, height: totalH, originX: 0, originY: 0, tiles: rawTiles };
  }

  if (arrangement === 'actual') {
    let cursorX = 0;
    for (const tile of rawTiles) {
      if (tile.sourceX !== null && tile.sourceY !== null) {
        tile.x = tile.sourceX;
        tile.y = tile.sourceY;
      } else {
        tile.x = cursorX;
        tile.y = 0;
      }
      cursorX = Math.max(cursorX, tile.x + tile.width);
    }
    return normalizeTileBounds(arrangement, rawTiles);
  }

  // 'custom' arrangement: apply user-provided offsets, fallback to side-by-side
  let fallbackX = 0;
  for (const tile of rawTiles) {
    const custom = customOffsets[tile.id];
    if (custom && Number.isFinite(Number(custom.x)) && Number.isFinite(Number(custom.y))) {
      tile.x = Math.round(Number(custom.x));
      tile.y = Math.round(Number(custom.y));
    } else {
      tile.x = fallbackX;
      tile.y = 0;
    }
    fallbackX = Math.max(fallbackX, tile.x + tile.width + gap);
  }
  return normalizeTileBounds(arrangement, rawTiles);
}

function normalizeTileBounds(arrangement, rawTiles) {
  let minX = Infinity;
  let minY = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  for (const tile of rawTiles) {
    minX = Math.min(minX, tile.x);
    minY = Math.min(minY, tile.y);
    maxX = Math.max(maxX, tile.x + tile.width);
    maxY = Math.max(maxY, tile.y + tile.height);
  }
  for (const tile of rawTiles) {
    tile.x -= minX;
    tile.y -= minY;
  }
  return {
    arrangement,
    width: Math.max(0, maxX - minX),
    height: Math.max(0, maxY - minY),
    originX: minX,
    originY: minY,
    tiles: rawTiles,
  };
}

/**
 * Computes client-side viewport transform for fit, 1:1 actual pixels, or 25%–400% zoom + pan.
 * Strictly client-side: never requests any Windows host display mode change.
 */
export function computeViewportTransform(viewport, workspace, viewState = {}) {
  const vw = Math.max(0, Number(viewport?.width) || 0);
  const vh = Math.max(0, Number(viewport?.height) || 0);
  const vLeft = Number(viewport?.left) || 0;
  const vTop = Number(viewport?.top) || 0;
  const ww = Math.max(0, Number(workspace?.width) || 0);
  const wh = Math.max(0, Number(workspace?.height) || 0);
  if (!vw || !vh || !ww || !wh) {
    return null;
  }

  const dpr = Math.max(0.5, Number(viewState.dpr) || 1);
  const mode = viewState.mode === 'actual' || viewState.mode === 'custom' ? viewState.mode : 'fit';
  const fitScale = Math.min(vw / ww, vh / wh);
  const zoom = clamp(Number(viewState.zoom ?? 1), MIN_ZOOM_SCALE, MAX_ZOOM_SCALE);

  let scale;
  if (mode === 'actual') {
    scale = 1 / dpr;
  } else if (mode === 'custom') {
    scale = fitScale * zoom;
  } else {
    scale = fitScale;
  }

  const scaledW = ww * scale;
  const scaledH = wh * scale;
  const centeredX = (vw - scaledW) / 2;
  const centeredY = (vh - scaledH) / 2;

  const minPanX = scaledW > vw ? vw - scaledW - centeredX : 0;
  const maxPanX = scaledW > vw ? -centeredX : 0;
  const minPanY = scaledH > vh ? vh - scaledH - centeredY : 0;
  const maxPanY = scaledH > vh ? -centeredY : 0;

  const panX = clamp(Number(viewState.panX) || 0, minPanX, maxPanX);
  const panY = clamp(Number(viewState.panY) || 0, minPanY, maxPanY);

  const offsetX = centeredX + panX;
  const offsetY = centeredY + panY;

  return {
    mode,
    scale,
    fitScale,
    zoom: mode === 'fit' ? 1 : mode === 'actual' ? clamp(scale / fitScale, MIN_ZOOM_SCALE, MAX_ZOOM_SCALE) : zoom,
    zoomPct: Math.round((mode === 'fit' ? 1 : mode === 'actual' ? scale * dpr : zoom) * 100),
    offsetX,
    offsetY,
    left: vLeft + offsetX,
    top: vTop + offsetY,
    width: scaledW,
    height: scaledH,
    panX,
    panY,
    minPanX,
    maxPanX,
    minPanY,
    maxPanY,
  };
}

/**
 * Applies inverse rotation from visually-displayed tile coordinates to raw captured
 * stream coordinates when a display tile is rotated on the client.
 */
export function unrotateNormalizedPoint(u, v, rotationDeg = 0) {
  const cu = clamp(u, 0, 1);
  const cv = clamp(v, 0, 1);
  switch (normalizeRotation(rotationDeg)) {
    case 90:
      return { x: cv, y: 1 - cu };
    case 180:
      return { x: 1 - cu, y: 1 - cv };
    case 270:
      return { x: 1 - cv, y: cu };
    default:
      return { x: cu, y: cv };
  }
}

/**
 * Forward rotation from raw captured stream coordinates to visually-displayed tile coordinates.
 * Exact inverse of unrotateNormalizedPoint().
 */
export function rotateNormalizedPoint(x, y, rotationDeg = 0) {
  const cx = clamp(x, 0, 1);
  const cy = clamp(y, 0, 1);
  switch (normalizeRotation(rotationDeg)) {
    case 90:
      return { u: 1 - cy, v: cx };
    case 180:
      return { u: 1 - cx, v: 1 - cy };
    case 270:
      return { u: cy, v: 1 - cx };
    default:
      return { u: cx, v: cy };
  }
}

/**
 * Forward-maps normalized [0, 1] host cursor coordinates on a specific displayId into
 * stage-local CSS pixel coordinates (accounting for layout, rotation, zoom, pan, letterbox).
 */
export function displayToWorkspacePoint(displayId, normX, normY, viewport, layout, transform, options = {}) {
  if (!viewport || !layout || !transform || !layout.tiles?.length) return null;
  const tile = layout.tiles.find((t) => t.id === String(displayId));
  if (!tile) return null;
  const applyClientRotation = Boolean(options.applyClientRotation);
  const { u, v } = applyClientRotation
    ? rotateNormalizedPoint(normX, normY, tile.rotation)
    : { u: clamp(normX, 0, 1), v: clamp(normY, 0, 1) };
  const wx = tile.x + u * Math.max(0, tile.width - 1);
  const wy = tile.y + v * Math.max(0, tile.height - 1);
  const clientX = transform.left + wx * transform.scale;
  const clientY = transform.top + wy * transform.scale;
  return {
    x: clientX - viewport.left,
    y: clientY - viewport.top,
    clientX,
    clientY,
    tile,
  };
}

/**
 * Reverse-maps a client viewport pointer coordinate (clientX, clientY) to the exact
 * target display ID and normalized [0, 1] coordinates for that display's WebRTC session.
 *
 * Accounts for:
 * - Viewport bounds and letterbox margins
 * - Zoom (25%–400%) and pan offsets
 * - Multi-display tile placement (horizontal 32:9, vertical, actual topology, custom)
 * - Optional display rotation
 * - Clamping to the nearest display during active drags (including cross-display drags)
 */
export function clientPointToWorkspaceDisplay(clientX, clientY, viewport, layout, transform, options = {}) {
  if (!viewport || !layout || !transform || !layout.tiles?.length) return null;
  const clampToNearest = Boolean(options.clampToNearest);
  const applyClientRotation = Boolean(options.applyClientRotation);

  if (
    !clampToNearest &&
    (clientX < viewport.left ||
      clientX >= viewport.left + viewport.width ||
      clientY < viewport.top ||
      clientY >= viewport.top + viewport.height)
  ) {
    return null;
  }

  const wx = (clientX - transform.left) / transform.scale;
  const wy = (clientY - transform.top) / transform.scale;

  // 1) Exact hit-test inside any tile
  for (const tile of layout.tiles) {
    if (wx >= tile.x && wx <= tile.x + tile.width && wy >= tile.y && wy <= tile.y + tile.height) {
      const denomX = Math.max(1, tile.width - 1);
      const denomY = Math.max(1, tile.height - 1);
      const rawU = clamp((wx - tile.x) / denomX, 0, 1);
      const rawV = clamp((wy - tile.y) / denomY, 0, 1);
      const mapped = applyClientRotation ? unrotateNormalizedPoint(rawU, rawV, tile.rotation) : { x: rawU, y: rawV };
      return { displayId: tile.id, x: mapped.x, y: mapped.y, inside: true, tile };
    }
  }

  if (!clampToNearest) return null;

  // 2) Nearest tile projection (used during drag across gaps or outside letterbox)
  let bestTile = null;
  let bestDistSq = Infinity;
  for (const tile of layout.tiles) {
    const cx = clamp(wx, tile.x, tile.x + tile.width);
    const cy = clamp(wy, tile.y, tile.y + tile.height);
    const dx = wx - cx;
    const dy = wy - cy;
    const dSq = dx * dx + dy * dy;
    if (dSq < bestDistSq) {
      bestDistSq = dSq;
      bestTile = tile;
    }
  }
  if (!bestTile) return null;
  const denomX = Math.max(1, bestTile.width - 1);
  const denomY = Math.max(1, bestTile.height - 1);
  const rawU = clamp((wx - bestTile.x) / denomX, 0, 1);
  const rawV = clamp((wy - bestTile.y) / denomY, 0, 1);
  const mapped = applyClientRotation ? unrotateNormalizedPoint(rawU, rawV, bestTile.rotation) : { x: rawU, y: rawV };
  return { displayId: bestTile.id, x: mapped.x, y: mapped.y, inside: false, tile: bestTile };
}

/**
 * Selects which displays belong to the requested workspace view mode.
 * View modes:
 * - 'primary': Primary display only
 * - 'extended': First owned/virtual display (fallback to non-primary, then primary)
 * - 'single': Specific displayId
 * - 'all': All available displays stitched in one workspace
 */
export function selectWorkspaceDisplays(displays, viewMode, selectedDisplayId = null) {
  const list = Array.isArray(displays) ? displays.filter(Boolean) : [];
  if (!list.length) return [];
  if (viewMode === 'all') return list;
  if (viewMode === 'primary') {
    return [list.find((d) => d.primary) || list[0]];
  }
  if (viewMode === 'extended') {
    const ownedVirt = list.find((d) => d.isVirtual && d.ownedByTailRemoteExtend);
    const anyVirt = list.find((d) => d.isVirtual);
    const secondary = list.find((d) => !d.primary);
    return [ownedVirt || anyVirt || secondary || list[0]];
  }
  const matched = selectedDisplayId ? list.find((d) => d.id === selectedDisplayId) : null;
  return [matched || list.find((d) => d.primary) || list[0]];
}

/**
 * Computes shared bitrate budget across active unpaused display streams.
 */
export function resolveSharedBandwidthPlan(activeStreamCount, { dataSaver = false, totalMbps = 40 } = {}) {
  const n = Math.max(1, Math.round(Number(activeStreamCount) || 1));
  const ceiling = dataSaver ? 3 : Math.max(6, Math.min(50, Number(totalMbps) || 40));
  const perStreamMbps = n === 1
    ? (dataSaver ? 3 : null)
    : Math.max(dataSaver ? 1 : 4, Math.floor(ceiling / n));
  return {
    streamCount: n,
    perStreamMbps,
    fpsCap: dataSaver ? 30 : 60,
  };
}
