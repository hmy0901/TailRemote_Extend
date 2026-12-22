import assert from 'node:assert/strict';
import test from 'node:test';
import { createCursorSyncController, resolvePredictionWindowMs } from '../web/cursor-sync.js';
import { decodeHostMessage } from '../web/input-sender.js';
import {
  clientPointToWorkspaceDisplay,
  computeViewportTransform,
  computeWorkspaceLayout,
  displayToWorkspacePoint,
  rotateNormalizedPoint,
  unrotateNormalizedPoint,
} from '../web/workspace-layout.js';

function encodeCursorPacket({ visible = true, inside = true, embedded = false, hasHotspot = true, x = 0.5, y = 0.5, hotX = 0, hotY = 0, seq = 1 }) {
  const buf = new ArrayBuffer(12);
  const v = new DataView(buf);
  let flags = 0;
  if (visible) flags |= 1;
  if (inside) flags |= 2;
  if (embedded) flags |= 4;
  if (hasHotspot) flags |= 8;
  v.setUint8(0, 0x17);
  v.setUint8(1, flags);
  v.setUint16(2, Math.round(x * 65535), true);
  v.setUint16(4, Math.round(y * 65535), true);
  v.setUint16(6, hotX, true);
  v.setUint16(8, hotY, true);
  v.setUint16(10, seq, true);
  return buf;
}

test('decodeHostMessage decodes opcode 0x17 cursor-state accurately', () => {
  const buf = encodeCursorPacket({ visible: true, inside: true, embedded: false, x: 0.25, y: 0.75, hotX: 4, hotY: 6, seq: 99 });
  const msg = decodeHostMessage(buf);
  assert.equal(msg.type, 'cursor-state');
  assert.equal(msg.visible, true);
  assert.equal(msg.insideDisplay, true);
  assert.equal(msg.embedded, false);
  assert.equal(msg.hasHotspot, true);
  assert.ok(Math.abs(msg.x - 0.25) < 0.001);
  assert.ok(Math.abs(msg.y - 0.75) < 0.001);
  assert.equal(msg.hotX, 4);
  assert.equal(msg.hotY, 6);
  assert.equal(msg.seq, 99);
});

test('host cursor moves away from center on static screen without local pointer input', () => {
  let nowMs = 1000;
  const cs = createCursorSyncController({ now: () => nowMs });
  cs.setActiveDisplay('DISPLAY2');
  const res = cs.applyHostCursorState('DISPLAY2', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.12, y: 0.88, seq: 1,
  });
  assert.equal(res.adopted, true);
  assert.ok(Math.abs(res.x - 0.12) < 1e-4);
  assert.ok(Math.abs(res.y - 0.88) < 1e-4);
  assert.equal(cs.getAuthoritativeCursor('DISPLAY2').insideDisplay, true);
});

test('prediction window protects responsive local mouse before reconciling to host', () => {
  let nowMs = 1000;
  const cs = createCursorSyncController({ now: () => nowMs });
  cs.setRttMs(28);
  assert.equal(resolvePredictionWindowMs(28), 58);
  cs.setActiveDisplay('D1');
  cs.recordLocalPointer('D1', 0.8, 0.2, 'local-mouse');

  nowMs = 1020; // inside 58ms window
  const early = cs.applyHostCursorState('D1', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.3, y: 0.3, seq: 2,
  });
  assert.equal(early.adopted, false);

  nowMs = 1100; // past prediction window
  const settled = cs.applyHostCursorState('D1', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.35, y: 0.4, seq: 3,
  });
  assert.equal(settled.adopted, true);
  assert.ok(Math.abs(settled.x - 0.35) < 1e-4);
});

test('single-display hides off-screen cursor; all-displays selects active monitor', () => {
  let nowMs = 100;
  const cs = createCursorSyncController({ now: () => nowMs });
  cs.setActiveDisplay('D1');
  cs.applyHostCursorState('D1', {
    type: 'cursor-state', visible: true, insideDisplay: false, embedded: false, x: 1, y: 0.5, seq: 1,
  });
  nowMs = 200;
  cs.applyHostCursorState('D2', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.2, y: 0.4, seq: 1,
  });

  // Single-display overlay hides when cursor left D1
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'teamviewer',
    hostCursor: cs.getAuthoritativeCursor('D1'),
    isAllDisplays: false,
  }), false);

  // All-displays picks D2 as authoritative
  const auth = cs.getAuthoritativeCursor();
  assert.equal(auth.displayId, 'D2');
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'teamviewer',
    hostCursor: auth,
    isAllDisplays: true,
  }), true);
});

test('no double cursor in Desktop Native mode with physical mouse inside stage', () => {
  const cs = createCursorSyncController({ now: () => 500 });
  cs.setActiveDisplay('D1');
  cs.recordLocalPointer('D1', 0.4, 0.4, 'local-mouse');
  const hostCursor = { displayId: 'D1', visible: true, insideDisplay: true, embedded: false, x: 0.4, y: 0.4 };
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'desktop',
    hardwarePointer: true,
    cursorEmbedded: false,
    hostCursor,
  }), false);
  // Leaving stage allows showing host cursor when Windows physical mouse moves
  cs.setHardwareMouseInStage(false);
  cs.applyHostCursorState('D1', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.7, y: 0.6, seq: 2,
  });
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'desktop',
    hardwarePointer: false,
    cursorEmbedded: false,
    hostCursor: cs.getAuthoritativeCursor('D1'),
  }), true);
});

test('displayToWorkspacePoint round-trips negative coords, 32:9, zoom 250%, and rotation', () => {
  const displays = [
    { id: 'L', x: -1920, y: 0, pixelWidth: 1920, pixelHeight: 1080, rotation: 90 },
    { id: 'R', x: 0, y: 0, pixelWidth: 1920, pixelHeight: 1080, rotation: 0 },
  ];
  const layout = computeWorkspaceLayout(displays, { arrangement: 'actual' });
  const viewport = { left: 0, top: 0, width: 1280, height: 720 };
  const tr = computeViewportTransform(viewport, layout, { mode: 'custom', zoom: 2.5, panX: -120, panY: 40 });

  for (const rot of [0, 90, 180, 270]) {
    const fwd = rotateNormalizedPoint(0.25, 0.7, rot);
    const inv = unrotateNormalizedPoint(fwd.u, fwd.v, rot);
    assert.ok(Math.abs(inv.x - 0.25) < 1e-6);
    assert.ok(Math.abs(inv.y - 0.7) < 1e-6);
  }

  const wsPt = displayToWorkspacePoint('L', 0.3, 0.6, viewport, layout, tr, { applyClientRotation: true });
  assert.ok(wsPt);
  const back = clientPointToWorkspaceDisplay(wsPt.clientX, wsPt.clientY, viewport, layout, tr, {
    clampToNearest: true,
    applyClientRotation: true,
  });
  assert.equal(back.displayId, 'L');
  assert.ok(Math.abs(back.x - 0.3) < 1e-3);
  assert.ok(Math.abs(back.y - 0.6) < 1e-3);
});

test('RDP mode hides unbacked overlay cursor and shows it on host 0x17 updates', () => {
  const cs = createCursorSyncController({ now: () => 1000 });
  cs.setActiveDisplay('D1');
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'rdp',
    hardwarePointer: false,
    cursorEmbedded: false,
    hostCursor: null,
  }), false);

  cs.applyHostCursorState('D1', {
    type: 'cursor-state', visible: true, insideDisplay: true, embedded: false, x: 0.2, y: 0.8, seq: 1,
  });
  assert.equal(cs.shouldRenderOverlayCursor({
    operationMode: 'rdp',
    hardwarePointer: false,
    cursorEmbedded: false,
    hostCursor: cs.getAuthoritativeCursor('D1'),
  }), true);
});
