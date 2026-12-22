#!/usr/bin/env node
import { createHash, createPrivateKey, createPublicKey, sign, verify } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { RELEASE_SIGNING_PUBKEY_SPKI_B64, UPDATE_REPO } from '../web/updater-policy.js';

function parseArgs(argv) {
  const args = {};
  for (let i = 2; i < argv.length; i++) {
    const key = argv[i];
    if (!key.startsWith('--')) continue;
    const name = key.slice(2);
    const next = argv[i + 1];
    if (next !== undefined && !next.startsWith('--')) {
      args[name] = next;
      i++;
    } else {
      args[name] = true;
    }
  }
  return args;
}

function sha256File(filePath) {
  const hash = createHash('sha256');
  hash.update(readFileSync(filePath));
  return hash.digest('hex');
}

function signPayloadEcdsaP256(payloadBuffer, privateKeyPem) {
  const privKey = createPrivateKey(privateKeyPem);
  const sig = sign('sha256', payloadBuffer, privKey);
  const pubKeyDer = Buffer.from(RELEASE_SIGNING_PUBKEY_SPKI_B64, 'base64');
  const pubKey = createPublicKey({ key: pubKeyDer, format: 'der', type: 'spki' });
  const ok = verify('sha256', payloadBuffer, pubKey, sig);
  if (!ok) {
    throw new Error('Private signing key does not match embedded TailRemote_Extend public key!');
  }
  return sig.toString('base64');
}

const args = parseArgs(process.argv);
const version = String(args.version || '').replace(/^v/i, '');
const tag = args.tag || `v${version}`;
const repo = args.repo || process.env.GITHUB_REPOSITORY || UPDATE_REPO;
const artifactsDir = args['artifacts-dir'] || 'release-artifacts';
const outputPath = args.output || join(artifactsDir, 'update-manifest.json');
const sumsPath = args['sums-output'] || join(artifactsDir, 'SHA256SUMS.txt');
const prerelease = args.prerelease === true || args.prerelease === 'true' || version.includes('-');
const channel = prerelease ? 'beta' : 'stable';
const notes = (typeof args.notes === 'string' && args.notes.trim()) ||
  (typeof args['notes-file'] === 'string' && existsSync(args['notes-file'])
    ? readFileSync(args['notes-file'], 'utf8').trim() : '') ||
  `TailRemote_Extend ${version}`;

if (!version) {
  console.error('Usage: generate-latest-json.mjs --version <x.y.z[-beta.1]> --artifacts-dir <dir> [--repo <owner/repo>] [--output <path>] [--sign-key <pemPath>]');
  process.exit(1);
}

const files = existsSync(artifactsDir) ? readdirSync(artifactsDir).sort() : [];

const matchers = [
  ['windows-x64-setup', (f) => /^TailRemote(?:_Extend)?-.*-windows-x64-setup\.exe$/i.test(f)],
  ['windows-x64', (f) => /^TailRemote(?:_Extend)?-.*-windows-x64\.zip$/i.test(f)],
  ['windows-viewer-x64-setup', (f) => /^TailRemote_Extend-.*-windows-viewer-x64-setup\.exe$/i.test(f)],
  ['windows-viewer-x64', (f) => /^TailRemote_Extend-.*-windows-viewer-x64\.zip$/i.test(f)],
  ['android-apk', (f) => /^TailRemote_Extend-.*\.apk$/i.test(f)],
];

const platforms = {};
const checksumLines = [];

for (const [platformKey, match] of matchers) {
  const filename = files.find(match);
  if (!filename) continue;
  const fullPath = join(artifactsDir, filename);
  const digest = sha256File(fullPath);
  platforms[platformKey] = {
    version,
    filename,
    urls: [
      `https://github.com/${repo}/releases/download/${tag}/${filename}`,
    ],
    sha256: digest,
  };
  checksumLines.push(`${digest}  ${filename}`);
}

if (!args['allow-partial']) {
  const requiredKeys = ['windows-x64-setup', 'windows-x64', 'windows-viewer-x64', 'android-apk'];
  const missing = requiredKeys.filter((k) => !platforms[k]);
  if (missing.length) {
    throw new Error('Missing release platform artifacts: ' + missing.join(', '));
  }
}

let notesI18n;
if (args['notes-i18n-file'] && existsSync(args['notes-i18n-file'])) {
  notesI18n = JSON.parse(readFileSync(args['notes-i18n-file'], 'utf8'));
}

const manifest = {
  schemaVersion: 2,
  product: 'TailRemote_Extend',
  repo,
  tag,
  version,
  channel,
  prerelease,
  pubDate: new Date().toISOString().slice(0, 10),
  releaseUrl: `https://github.com/${repo}/releases/tag/${tag}`,
  historyUrl: `https://github.com/${repo}/releases`,
  sourceUrl: `https://github.com/${repo}/tree/${tag}`,
  notes,
  ...(notesI18n ? { notesI18n } : {}),
  platforms,
};

const manifestText = JSON.stringify(manifest, null, 2) + '\n';
mkdirSync(dirname(outputPath), { recursive: true });
writeFileSync(outputPath, manifestText, 'utf8');

const manifestSha = createHash('sha256').update(manifestText).digest('hex');
checksumLines.push(`${manifestSha}  update-manifest.json`);
const sumsText = checksumLines.join('\n') + '\n';
mkdirSync(dirname(sumsPath), { recursive: true });
writeFileSync(sumsPath, sumsText, 'utf8');

const signKeyPath = args['sign-key'];
const signKeyEnv = process.env.RELEASE_SIGNING_PRIVATE_KEY;
const privateKeyPem = signKeyPath && existsSync(signKeyPath)
  ? readFileSync(signKeyPath, 'utf8')
  : (signKeyEnv && signKeyEnv.trim() ? signKeyEnv : null);

if (privateKeyPem) {
  const manifestSig = signPayloadEcdsaP256(Buffer.from(manifestText, 'utf8'), privateKeyPem);
  writeFileSync(`${outputPath}.sig`, manifestSig + '\n', 'utf8');

  const sumsSig = signPayloadEcdsaP256(Buffer.from(sumsText, 'utf8'), privateKeyPem);
  writeFileSync(`${sumsPath}.sig`, sumsSig + '\n', 'utf8');
  console.log(`Signed ${outputPath}.sig and ${sumsPath}.sig (verified against pinned ECDSA P-256 public key).`);
} else if (args['require-sign']) {
  throw new Error('Signing key required (--require-sign) but neither --sign-key nor RELEASE_SIGNING_PRIVATE_KEY was provided.');
}

console.log(`Generated ${outputPath} (${channel}) for ${tag} with platforms: ${Object.keys(platforms).join(', ') || '(none)'}`);
