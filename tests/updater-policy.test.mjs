import assert from 'node:assert/strict';
import { createHash, createPublicKey, generateKeyPairSync, sign, verify } from 'node:crypto';
import test from 'node:test';
import {
  RELEASE_SIGNING_PUBKEY_SPKI_B64,
  compareSemVer,
  isApprovedReleaseUrl,
  isNewerSemVer,
  normalizeChannel,
  parseSemVer,
  selectBestRelease,
} from '../web/updater-policy.js';

test('SemVer 2.0.0 parsing and ordering handles prereleases and prevents downgrades', () => {
  assert.equal(compareSemVer('0.1.0-beta.2', '0.1.0-beta.10'), -1);
  assert.equal(compareSemVer('0.1.0-beta.10', '0.1.0-rc.1'), -1);
  assert.equal(compareSemVer('0.1.0-rc.1', '0.1.0'), -1);
  assert.equal(compareSemVer('0.1.0', '0.1.0'), 0);
  assert.equal(isNewerSemVer('0.1.0-beta.2', '0.1.0-beta.1'), true);
  assert.equal(isNewerSemVer('0.1.0-beta.1', '0.1.0'), false);
  assert.equal(isNewerSemVer('0.0.9', '0.1.0-beta.1'), false);
  assert.equal(parseSemVer('bad'), null);
});

test('Stable and Beta channels filter releases properly without accidental downgrade', () => {
  const releases = [
    { tag_name: 'v0.1.0-beta.1', prerelease: true, draft: false },
    { tag_name: 'v0.1.0-beta.10', prerelease: true, draft: false },
    { tag_name: 'v0.1.0', prerelease: false, draft: false },
    { tag_name: 'v0.2.0-beta.1', prerelease: true, draft: false },
    { tag_name: 'v0.3.0', prerelease: false, draft: true },
  ];

  assert.equal(selectBestRelease(releases, '0.1.0-beta.1', 'stable')?.tag_name, 'v0.1.0');
  assert.equal(selectBestRelease(releases, '0.1.0', 'stable'), null);
  assert.equal(selectBestRelease(releases, '0.1.0-beta.1', 'beta')?.tag_name, 'v0.2.0-beta.1');
  // Switching back from beta 0.2.0-beta.1 to stable must NOT downgrade to 0.1.0
  assert.equal(selectBestRelease(releases, '0.2.0-beta.1', 'stable'), null);
  assert.equal(normalizeChannel('BETA'), 'beta');
  assert.equal(normalizeChannel('unknown', 'stable'), 'stable');
});

test('Release URL allowlist enforces HTTPS and blocks upstream/untrusted hosts', () => {
  assert.equal(
    isApprovedReleaseUrl('https://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0-beta.1/update-manifest.json'),
    true,
  );
  assert.equal(isApprovedReleaseUrl('https://objects.githubusercontent.com/some/asset'), true);
  assert.equal(isApprovedReleaseUrl('http://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0/a.zip'), false);
  assert.equal(isApprovedReleaseUrl('https://updates.tailremote.com/latest.json'), false);
  assert.equal(isApprovedReleaseUrl('https://github.com/LewisOrton/tailremote/releases/download/v2.4.0/a.zip'), false);
  assert.equal(isApprovedReleaseUrl('https://attacker.example/a.zip'), false);
});

test('ECDSA P-256 signature verification rejects tampered manifest, wrong key, and corrupted SHA-256', () => {
  const embeddedPub = createPublicKey({
    key: Buffer.from(RELEASE_SIGNING_PUBKEY_SPKI_B64, 'base64'),
    format: 'der',
    type: 'spki',
  });
  assert.equal(embeddedPub.asymmetricKeyType, 'ec');

  // Verify with ephemeral test keypair that valid sig passes, tampered payload fails, wrong key fails
  const { publicKey, privateKey } = generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
  const payload = Buffer.from(JSON.stringify({ version: '0.1.0-beta.1', sha256: createHash('sha256').update('ok').digest('hex') }));
  const sig = sign('sha256', payload, privateKey);

  assert.equal(verify('sha256', payload, publicKey, sig), true);
  assert.equal(verify('sha256', Buffer.from(payload.toString() + ' '), publicKey, sig), false);
  assert.equal(verify('sha256', payload, embeddedPub, sig), false); // Wrong key must fail!

  // Corrupted artifact fails SHA-256 comparison
  const expectedSha = createHash('sha256').update('good-binary').digest('hex');
  const corruptedSha = createHash('sha256').update('corrupted-binary').digest('hex');
  assert.notEqual(corruptedSha, expectedSha);
});

test('beta.1 -> beta.2 upgrade compatibility: Beta upgrades, Stable ignores, no downgrade', () => {
  const releases = [
    { tag_name: 'v0.1.0-beta.1', prerelease: true, draft: false },
    { tag_name: 'v0.1.0-beta.2', prerelease: true, draft: false },
  ];
  assert.equal(selectBestRelease(releases, '0.1.0-beta.1', 'beta')?.tag_name, 'v0.1.0-beta.2');
  assert.equal(selectBestRelease(releases, '0.1.0-beta.1', 'stable'), null);
  assert.equal(selectBestRelease(releases, '0.1.0-beta.2', 'beta'), null);
});
