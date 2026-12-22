// TailRemote_Extend Stable / Beta Auto-Update Policy (SemVer 2.0.0 + HTTPS Allowlist)

export const UPDATE_REPO = 'hmy0901/TailRemote_Extend';
export const UPDATE_RELEASES_API = `https://api.github.com/repos/${UPDATE_REPO}/releases?per_page=20`;
export const UPDATE_RELEASES_URL = `https://github.com/${UPDATE_REPO}/releases`;

// Pinned ECDSA P-256 release manifest signing public key (SPKI base64).
export const RELEASE_SIGNING_PUBKEY_SPKI_B64 =
  'MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEiHovv4dmaHoKam7UapKQ6GrPl7zLbX47jH+xJWS7t1h4ss6Mn2vnfOLGXpj/hKMlijw7QuX+z/v/l7Ri5T5HLw==';

export function normalizeChannel(raw, fallback = 'stable') {
  const s = String(raw ?? '').trim().toLowerCase();
  if (s === 'beta' || s === 'prerelease') return 'beta';
  if (s === 'stable' || s === 'release') return 'stable';
  return fallback;
}

export function parseSemVer(raw) {
  let s = String(raw ?? '').trim();
  if (s.startsWith('v') || s.startsWith('V')) s = s.slice(1);
  if (!s) return null;
  const plus = s.indexOf('+');
  if (plus >= 0) s = s.slice(0, plus);
  let core = s;
  let prerelease = [];
  const dash = s.indexOf('-');
  if (dash >= 0) {
    core = s.slice(0, dash);
    const preStr = s.slice(dash + 1);
    if (!preStr) return null;
    prerelease = preStr.split('.');
    if (prerelease.some((id) => !id || !/^[0-9A-Za-z-]+$/.test(id))) return null;
  }
  const parts = core.split('.');
  if (parts.length < 2 || parts.length > 3) return null;
  if (parts.some((p) => !/^\d+$/.test(p))) return null;
  return {
    major: Number(parts[0]),
    minor: Number(parts[1]),
    patch: parts.length === 3 ? Number(parts[2]) : 0,
    prerelease,
  };
}

export function compareSemVer(aRaw, bRaw) {
  const a = typeof aRaw === 'string' ? parseSemVer(aRaw) : aRaw;
  const b = typeof bRaw === 'string' ? parseSemVer(bRaw) : bRaw;
  if (!a || !b) return 0;
  if (a.major !== b.major) return a.major < b.major ? -1 : 1;
  if (a.minor !== b.minor) return a.minor < b.minor ? -1 : 1;
  if (a.patch !== b.patch) return a.patch < b.patch ? -1 : 1;

  const aPre = a.prerelease.length > 0;
  const bPre = b.prerelease.length > 0;
  if (!aPre && !bPre) return 0;
  if (!aPre && bPre) return 1;
  if (aPre && !bPre) return -1;

  const n = Math.min(a.prerelease.length, b.prerelease.length);
  for (let i = 0; i < n; i++) {
    const sa = a.prerelease[i];
    const sb = b.prerelease[i];
    if (sa === sb) continue;
    const na = /^\d+$/.test(sa);
    const nb = /^\d+$/.test(sb);
    if (na && nb) {
      const diff = Number(sa) - Number(sb);
      if (diff !== 0) return diff < 0 ? -1 : 1;
      continue;
    }
    if (na !== nb) return na ? -1 : 1;
    return sa < sb ? -1 : 1;
  }
  if (a.prerelease.length !== b.prerelease.length) {
    return a.prerelease.length < b.prerelease.length ? -1 : 1;
  }
  return 0;
}

export function isNewerSemVer(candidate, current) {
  const a = parseSemVer(candidate);
  const b = parseSemVer(current);
  if (!a || !b) return false;
  return compareSemVer(a, b) > 0;
}

export function selectBestRelease(releases, currentVersion, channel = 'stable') {
  const ch = normalizeChannel(channel, 'stable');
  const cur = parseSemVer(currentVersion);
  if (!cur || !Array.isArray(releases)) return null;

  let best = null;
  let bestVer = null;
  for (const rel of releases) {
    if (!rel || rel.draft) continue;
    const ver = parseSemVer(rel.version || rel.tag_name || rel.tag);
    if (!ver) continue;
    const isPre = Boolean(rel.prerelease) || ver.prerelease.length > 0;
    if (ch === 'stable' && isPre) continue;
    if (compareSemVer(ver, cur) <= 0) continue;
    if (!best || compareSemVer(ver, bestVer) > 0) {
      best = rel;
      bestVer = ver;
    }
  }
  return best;
}

export function isApprovedReleaseUrl(url) {
  try {
    const u = new URL(String(url));
    if (u.protocol !== 'https:') return false;
    if (u.username || u.password) return false;
    if (u.port && u.port !== '443') return false;
    const host = u.hostname.toLowerCase();
    if (host === 'github.com') {
      return u.pathname.toLowerCase().startsWith(`/${UPDATE_REPO.toLowerCase()}/`);
    }
    return [
      'api.github.com',
      'objects.githubusercontent.com',
      'release-assets.githubusercontent.com',
      'github-releases.githubusercontent.com',
    ].includes(host);
  } catch {
    return false;
  }
}
