import assert from 'node:assert/strict';
import test from 'node:test';
import {
  DEFAULT_INPUT_SETTINGS,
  canSyncClipboardDirection,
  classifyTwoFingerGesture,
  computeRelativeDelta,
  createTouchGestureRecognizer,
  matchesHotkeyEvent,
  normalizeInputSettings,
  parseHotkeySpec,
  resolveModeForPointer,
} from '../web/input-modes.js';

test('auto-detects pointerType cleanly without relying solely on OS', () => {
  assert.equal(resolveModeForPointer('mouse', 'rdp', true), 'desktop');
  assert.equal(resolveModeForPointer('pen', 'desktop', true), 'rdp');
  assert.equal(resolveModeForPointer('touch', 'desktop', true), 'rdp');
  assert.equal(resolveModeForPointer('touch', 'teamviewer', true), 'teamviewer');
  // When autoDetectDevice is disabled, user choice persists.
  assert.equal(resolveModeForPointer('mouse', 'teamviewer', false), 'teamviewer');
});

test('RDP absolute touch handles tap, long-press right click, drag, and double tap', () => {
  const rec = createTouchGestureRecognizer(() => ({ ...DEFAULT_INPUT_SETTINGS, dragThresholdPx: 8, doubleTapMs: 300 }));
  rec.begin(1, 100, 100, 1000, 'rdp');
  const click = rec.end(1, 1050);
  assert.equal(click.kind, 'left-click');
  assert.equal(click.x, 100);

  rec.begin(2, 102, 102, 1150, 'rdp');
  const dbl = rec.end(2, 1200);
  assert.equal(dbl.kind, 'double-click');

  rec.begin(3, 200, 200, 2000, 'rdp');
  const rclick = rec.triggerLongPress(3);
  assert.equal(rclick.kind, 'right-click');
  assert.equal(rec.end(3, 2500).kind, 'none');

  rec.begin(4, 300, 300, 3000, 'rdp');
  const start = rec.move(4, 320, 310);
  assert.equal(start.kind, 'drag-start');
  assert.equal(rec.move(4, 360, 330).kind, 'drag-move');
  assert.equal(rec.end(4, 3100).kind, 'drag-end');
});

test('TeamViewer relative touch never jumps on lift and supports double-tap drag', () => {
  const rec = createTouchGestureRecognizer(() => ({ ...DEFAULT_INPUT_SETTINGS, dragThresholdPx: 8, doubleTapMs: 300 }));
  rec.begin(1, 50, 50, 1000, 'teamviewer');
  assert.equal(rec.move(1, 70, 60).kind, 'relative-move');
  assert.equal(rec.end(1, 1100).kind, 'none');

  // Lifting and touching at (800, 600) produces no jump action; only delta moves cursor.
  rec.begin(2, 800, 600, 1500, 'teamviewer');
  assert.equal(rec.move(2, 802, 601).kind, 'none');
  const rel = rec.move(2, 820, 610);
  assert.equal(rel.kind, 'relative-move');
  assert.equal(rel.dx, 18);
  assert.equal(rel.dy, 9);
  assert.equal(rec.end(2, 1600).kind, 'none');

  // Double-tap-and-hold drag in TeamViewer mode
  rec.begin(3, 400, 400, 2000, 'teamviewer');
  assert.equal(rec.end(3, 2040).kind, 'left-click');
  const armed = rec.begin(4, 402, 402, 2150, 'teamviewer');
  assert.equal(armed.isDoubleArm, true);
  assert.equal(rec.move(4, 430, 410).kind, 'relative-drag-start');
  assert.equal(rec.move(4, 460, 420).kind, 'relative-drag-move');
  assert.equal(rec.end(4, 2300).kind, 'drag-end');

  // Cancel during drag always signals drag-end so button never gets stuck
  rec.begin(5, 100, 100, 3000, 'rdp');
  rec.move(5, 140, 100);
  assert.equal(rec.cancel().kind, 'drag-end');
});

test('relative sensitivity and acceleration scale deltas smoothly', () => {
  const slow = computeRelativeDelta(10, 0, 1000, 500, 0.05, { relativeSensitivity: 1.5, relativeAcceleration: 1.0 });
  const fast = computeRelativeDelta(10, 0, 1000, 500, 1.5, { relativeSensitivity: 1.5, relativeAcceleration: 1.0 });
  assert.ok(fast.gain > slow.gain);
  assert.ok(fast.dx > slow.dx);
});

test('hotkey parser, clipboard privacy, and 2-finger gesture disambiguation', () => {
  const spec = parseHotkeySpec('Ctrl+Alt+Pause');
  assert.equal(matchesHotkeyEvent({ ctrlKey: true, altKey: true, shiftKey: false, metaKey: false, code: 'Pause', key: 'Pause' }, spec), true);
  assert.equal(matchesHotkeyEvent({ ctrlKey: true, altKey: false, shiftKey: false, metaKey: false, code: 'Pause', key: 'Pause' }, spec), false);

  assert.equal(canSyncClipboardDirection('bidirectional', 'client-to-host'), true);
  assert.equal(canSyncClipboardDirection('host-to-client', 'host-to-client'), true);
  assert.equal(canSyncClipboardDirection('host-to-client', 'client-to-host'), false);
  assert.equal(canSyncClipboardDirection('disabled', 'host-to-client'), false);

  assert.equal(classifyTwoFingerGesture(100, 104, 5), 'pending');
  assert.equal(classifyTwoFingerGesture(100, 160, 12), 'pinch');
  assert.equal(classifyTwoFingerGesture(100, 103, 45), 'scroll');

  const norm = normalizeInputSettings({ longPressMs: 100, relativeSensitivity: 99, toolbarOpacity: 0.1 });
  assert.equal(norm.longPressMs, 250);
  assert.equal(norm.relativeSensitivity, 3.0);
  assert.equal(norm.toolbarOpacity, 0.4);
});
