import assert from 'node:assert/strict';
import test from 'node:test';
import { computeJitterBufferTargetMs } from '../web/codec.js';
import { formatNetworkPath, formatPipelineEstimateMs } from '../web/panel-stream.js';
import { resolveSharedBandwidthPlan } from '../web/workspace-layout.js';

test('jitter buffer avoids null ~50ms browser default on LAN/tailnet links', () => {
  assert.equal(computeJitterBufferTargetMs(5, 'low-latency'), 0);
  assert.equal(computeJitterBufferTargetMs(18, 'low-latency'), 0);
  assert.equal(computeJitterBufferTargetMs(35, 'low-latency'), 10);
  assert.equal(computeJitterBufferTargetMs(75, 'low-latency'), 25);

  assert.equal(computeJitterBufferTargetMs(8, 'balanced'), 0);
  assert.equal(computeJitterBufferTargetMs(15, 'balanced'), 12);
  assert.equal(computeJitterBufferTargetMs(40, 'balanced'), 25);
  assert.equal(computeJitterBufferTargetMs(95, 'balanced'), 45);

  assert.equal(computeJitterBufferTargetMs(10, 'quality'), 15);
  assert.equal(computeJitterBufferTargetMs(50, 'quality'), 35);
  assert.equal(computeJitterBufferTargetMs(100, 'quality'), 60);
});

test('diagnostics clearly distinguish RTT from E2E and label Tailscale/DERP/LAN', () => {
  assert.equal(formatNetworkPath('direct'), 'Tailscale Direct');
  assert.equal(formatNetworkPath('lan'), 'LAN Direct');
  assert.equal(formatNetworkPath('relay:tpe'), 'DERP Relay (tpe)');

  const est = formatPipelineEstimateMs({ encodeMs: 4.2, rttMs: 12, jitterMs: 3.5, decodeMs: 5.1 });
  assert.ok(est.includes('partial'));
  assert.ok(est.includes('excl. display scanout'));
  assert.ok(est.includes('enc 4.2'));
  assert.ok(est.includes('rtt/2 6.0'));
  assert.ok(est.includes('jb 3.5'));
  assert.ok(est.includes('dec 5.1'));
});

test('multi-stream shared bandwidth plan preserves quality across 1..4 displays', () => {
  const one = resolveSharedBandwidthPlan(1, { dataSaver: false, totalMbps: 40 });
  assert.equal(one.perStreamMbps, null);
  const two = resolveSharedBandwidthPlan(2, { dataSaver: false, totalMbps: 40 });
  assert.equal(two.perStreamMbps, 20);
  const four = resolveSharedBandwidthPlan(4, { dataSaver: false, totalMbps: 40 });
  assert.equal(four.perStreamMbps, 10);
});
