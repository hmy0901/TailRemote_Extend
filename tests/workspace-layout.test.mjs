import assert from 'node:assert/strict';
import test from 'node:test';
import {
  MAX_ZOOM_SCALE,
  MIN_ZOOM_SCALE,
  clientPointToWorkspaceDisplay,
  computeViewportTransform,
  computeWorkspaceLayout,
  resolveSharedBandwidthPlan,
  selectWorkspaceDisplays,
  unrotateNormalizedPoint,
} from '../web/workspace-layout.js';
import { inputSender } from '../web/input-sender.js';

const dual1080p = [
  { id: 'disp-1', name: 'Primary', x: 0, y: 0, pixelWidth: 1920, pixelHeight: 1080, width: 1920, height: 1080, dpi: 96, primary: true, isVirtual: false },
  { id: 'disp-2', name: 'Virtual Display', x: 1920, y: 0, pixelWidth: 1920, pixelHeight: 1080, width: 1920, height: 1080, dpi: 96, primary: false, isVirtual: true, ownedByTailRemoteExtend: true },
];

test('dual 1920x1080 horizontal workspace stitches to exact 3840x1080 (32:9)', () => {
  const layout = computeWorkspaceLayout(dual1080p, { arrangement: 'horizontal' });
  assert.equal(layout.width, 3840);
  assert.equal(layout.height, 1080);
  assert.equal(layout.tiles.length, 2);
  assert.equal(layout.tiles[0].x, 0);
  assert.equal(layout.tiles[1].x, 1920);
  assert.equal(Number((layout.width / layout.height).toFixed(4)), Number((32 / 9).toFixed(4)));
});

test('vertical arrangement stacks displays and centers narrower display', () => {
  const mixed = [
    { id: 'a', pixelWidth: 2560, pixelHeight: 1440 },
    { id: 'b', pixelWidth: 1920, pixelHeight: 1080 },
  ];
  const layout = computeWorkspaceLayout(mixed, { arrangement: 'vertical' });
  assert.equal(layout.width, 2560);
  assert.equal(layout.height, 2520);
  assert.equal(layout.tiles[0].x, 0);
  assert.equal(layout.tiles[0].y, 0);
  assert.equal(layout.tiles[1].x, 320);
  assert.equal(layout.tiles[1].y, 1440);
});

test('actual topology preserves negative Windows coordinates and mixed DPIs', () => {
  const negTopology = [
    { id: 'left-virt', x: -1920, y: -120, pixelWidth: 1920, pixelHeight: 1080, dpi: 144, isVirtual: true },
    { id: 'main', x: 0, y: 0, pixelWidth: 2560, pixelHeight: 1440, dpi: 96, primary: true },
  ];
  const layout = computeWorkspaceLayout(negTopology, { arrangement: 'actual' });
  assert.equal(layout.originX, -1920);
  assert.equal(layout.originY, -120);
  assert.equal(layout.width, 4480);
  assert.equal(layout.height, 1560);
  assert.equal(layout.tiles[0].x, 0);
  assert.equal(layout.tiles[0].y, 0);
  assert.equal(layout.tiles[1].x, 1920);
  assert.equal(layout.tiles[1].y, 120);
});

test('custom arrangement applies user offsets', () => {
  const layout = computeWorkspaceLayout(dual1080p, {
    arrangement: 'custom',
    customOffsets: { 'disp-1': { x: 100, y: 200 }, 'disp-2': { x: 2100, y: 50 } },
  });
  assert.equal(layout.width, 3920);
  assert.equal(layout.height, 1230);
  assert.equal(layout.tiles[0].x, 0);
  assert.equal(layout.tiles[0].y, 150);
  assert.equal(layout.tiles[1].x, 2000);
  assert.equal(layout.tiles[1].y, 0);
});

test('viewport transform clamps client zoom strictly within 25%–400% and handles letterbox + pan', () => {
  const layout = computeWorkspaceLayout(dual1080p, { arrangement: 'horizontal' });
  const viewport = { left: 0, top: 0, width: 1920, height: 1080 };

  const fit = computeViewportTransform(viewport, layout, { mode: 'fit' });
  assert.equal(fit.scale, 0.5);
  assert.equal(fit.offsetX, 0);
  assert.equal(fit.offsetY, 270); // letterbox top & bottom

  const minClamped = computeViewportTransform(viewport, layout, { mode: 'custom', zoom: 0.05 });
  assert.equal(minClamped.zoom, MIN_ZOOM_SCALE);
  assert.equal(minClamped.zoomPct, 25);

  const maxClamped = computeViewportTransform(viewport, layout, { mode: 'custom', zoom: 10.0, panX: 99999, panY: -99999 });
  assert.equal(maxClamped.zoom, MAX_ZOOM_SCALE);
  assert.equal(maxClamped.zoomPct, 400);
  assert.equal(maxClamped.panX, maxClamped.maxPanX);
  assert.equal(maxClamped.panY, maxClamped.minPanY);

  const oneToOne = computeViewportTransform(viewport, layout, { mode: 'actual', dpr: 2 });
  assert.equal(oneToOne.scale, 0.5);
});

test('inverse coordinate projection maps letterboxed dual 32:9 clicks and cross-display drags accurately', () => {
  const layout = computeWorkspaceLayout(dual1080p, { arrangement: 'horizontal' });
  const viewport = { left: 100, top: 50, width: 1920, height: 1080 };
  const transform = computeViewportTransform(viewport, layout, { mode: 'fit' });

  // Letterbox area above image returns null when not dragging
  assert.equal(clientPointToWorkspaceDisplay(500, 60, viewport, layout, transform), null);

  // Center of left display (1920*0.5 = 960 wide, center at x = 100 + 480, y = 50 + 270 + 270)
  const hitLeft = clientPointToWorkspaceDisplay(100 + 480, 50 + 270 + 270, viewport, layout, transform);
  assert.equal(hitLeft.displayId, 'disp-1');
  assert.equal(hitLeft.inside, true);
  assert.ok(Math.abs(hitLeft.x - 0.5) < 0.01);
  assert.ok(Math.abs(hitLeft.y - 0.5) < 0.01);

  // Center of right display (x = 100 + 960 + 480)
  const hitRight = clientPointToWorkspaceDisplay(100 + 1440, 50 + 540, viewport, layout, transform);
  assert.equal(hitRight.displayId, 'disp-2');
  assert.equal(hitRight.inside, true);
  assert.ok(Math.abs(hitRight.x - 0.5) < 0.01);

  // Dragging outside top letterbox clamps to nearest display edge
  const clampedDrag = clientPointToWorkspaceDisplay(100 + 1440, 55, viewport, layout, transform, { clampToNearest: true });
  assert.equal(clampedDrag.displayId, 'disp-2');
  assert.equal(clampedDrag.inside, false);
  assert.equal(clampedDrag.y, 0);
});

test('unrotateNormalizedPoint handles 0/90/180/270 degree rotations', () => {
  assert.deepEqual(unrotateNormalizedPoint(0.2, 0.8, 0), { x: 0.2, y: 0.8 });
  const r90 = unrotateNormalizedPoint(0.2, 0.8, 90);
  assert.ok(Math.abs(r90.x - 0.8) < 1e-6 && Math.abs(r90.y - 0.8) < 1e-6);
  const r180 = unrotateNormalizedPoint(0.2, 0.8, 180);
  assert.ok(Math.abs(r180.x - 0.8) < 1e-6 && Math.abs(r180.y - 0.2) < 1e-6);
  const r270 = unrotateNormalizedPoint(0.2, 0.8, 270);
  assert.ok(Math.abs(r270.x - 0.2) < 1e-6 && Math.abs(r270.y - 0.2) < 1e-6);
});

test('selectWorkspaceDisplays resolves primary, extended, single, and all modes', () => {
  assert.deepEqual(selectWorkspaceDisplays(dual1080p, 'primary').map((d) => d.id), ['disp-1']);
  assert.deepEqual(selectWorkspaceDisplays(dual1080p, 'extended').map((d) => d.id), ['disp-2']);
  assert.deepEqual(selectWorkspaceDisplays(dual1080p, 'single', 'disp-2').map((d) => d.id), ['disp-2']);
  assert.deepEqual(selectWorkspaceDisplays(dual1080p, 'all').map((d) => d.id), ['disp-1', 'disp-2']);
});

test('resolveSharedBandwidthPlan allocates fair per-stream ceilings for multi-stream', () => {
  const single = resolveSharedBandwidthPlan(1, { dataSaver: false });
  assert.equal(single.perStreamMbps, null);
  const dual = resolveSharedBandwidthPlan(2, { dataSaver: false, totalMbps: 40 });
  assert.equal(dual.perStreamMbps, 20);
  const dualSaver = resolveSharedBandwidthPlan(2, { dataSaver: true });
  assert.equal(dualSaver.perStreamMbps, 1);
  assert.equal(dualSaver.fpsCap, 30);
});

test('inputSender encodes button-up-no-warp (0x09) and release-inputs control frame', () => {
  const sent = [];
  const fakeChannel = {
    readyState: 'open',
    bufferedAmount: 0,
    send(payload) { sent.push(payload); },
    addEventListener() {},
  };
  const send = inputSender(fakeChannel, null);
  send({ type: 'button-up-no-warp', button: 0, modifiers: 2 });
  assert.equal(sent.length, 1);
  const bytes = new Uint8Array(sent[0]);
  assert.deepEqual([...bytes], [0x09, 0x02, 0x00]);

  send({ type: 'release-inputs' });
  assert.equal(sent[1], 'release-inputs');
});
