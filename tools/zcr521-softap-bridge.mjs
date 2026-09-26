import http from 'node:http';
import net from 'node:net';
import crypto from 'node:crypto';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import path from 'node:path';
import fs from 'node:fs';
import { fileURLToPath } from 'node:url';
import { postMcpHandshake } from './zcr521-mcp-handshake.mjs';

const execFileAsync = promisify(execFile);
const modulePath = fileURLToPath(import.meta.url);
const root = path.dirname(modulePath);
const LOG_PREFIX = '[zcr521-bridge]';

// Auto resolves in this order. The LAN leg is skipped unless ZCR521_LAN_HOST is
// set, and USB/ADB is intentionally last: it is a development fallback, not a
// production link.
const TRANSPORT_MODES = ['softap', 'lan', 'usb', 'auto'];
const AUTO_LEGS = ['softap', 'lan', 'usb'];
const LEG_LABEL = { softap: 'SoftAP', lan: 'LAN', usb: 'USB ADB' };
const MEMBRIDGE_PORT = 27443;
const LOOPBACK_ALLOW = ['127.0.0.0/8', '::1/128'];
const hopByHop = new Set([
  'connection', 'keep-alive', 'proxy-authenticate', 'proxy-authorization',
  'te', 'trailer', 'transfer-encoding', 'upgrade',
]);

/* ------------------------------------------------------------------ *
 * Address and allowlist helpers
 * ------------------------------------------------------------------ */

function isPrivateIpv4(value) {
  const parts = String(value).split('.').map(Number);
  if (parts.length !== 4 || parts.some((part) => !Number.isInteger(part) || part < 0 || part > 255)) return false;
  if (parts[0] === 10) return true;
  if (parts[0] === 172 && parts[1] >= 16 && parts[1] <= 31) return true;
  return parts[0] === 192 && parts[1] === 168;
}

function parseIpv4Octets(text) {
  const raw = String(text || '').trim();
  const parts = raw.split('.');
  if (parts.length !== 4) return null;
  const octets = [];
  for (const part of parts) {
    if (!/^\d{1,3}$/.test(part)) return null;
    const octet = Number(part);
    if (octet > 255) return null;
    octets.push(octet);
  }
  return octets;
}

function parseIpv4ToBigInt(text) {
  const octets = parseIpv4Octets(text);
  if (!octets) return null;
  return (BigInt(octets[0]) << 24n) | (BigInt(octets[1]) << 16n)
    | (BigInt(octets[2]) << 8n) | BigInt(octets[3]);
}

function parseIpv6ToBigInt(text) {
  let value = String(text || '').trim().toLowerCase();
  if (!value) return null;
  const zoneIndex = value.indexOf('%');
  if (zoneIndex >= 0) value = value.slice(0, zoneIndex);
  if (!value || !/^[0-9a-f:.]+$/.test(value)) return null;

  const lastColon = value.lastIndexOf(':');
  if (lastColon >= 0 && value.slice(lastColon + 1).includes('.')) {
    const octets = parseIpv4Octets(value.slice(lastColon + 1));
    if (!octets) return null;
    const high = ((octets[0] << 8) | octets[1]).toString(16);
    const low = ((octets[2] << 8) | octets[3]).toString(16);
    value = `${value.slice(0, lastColon + 1)}${high}:${low}`;
  }

  const halves = value.split('::');
  if (halves.length > 2) return null;
  const head = halves[0] ? halves[0].split(':') : [];
  const tail = halves.length === 2 ? (halves[1] ? halves[1].split(':') : []) : [];
  if (halves.length === 1 && head.length !== 8) return null;
  if (halves.length === 2 && head.length + tail.length > 8) return null;
  for (const group of [...head, ...tail]) {
    if (!/^[0-9a-f]{1,4}$/.test(group)) return null;
  }
  const fill = halves.length === 2 ? 8 - head.length - tail.length : 0;
  const groups = [...head, ...new Array(fill).fill('0'), ...tail];
  if (groups.length !== 8) return null;
  let result = 0n;
  for (const group of groups) result = (result << 16n) | BigInt(`0x${group}`);
  return result;
}

// Dual-stack listeners report IPv4 peers as ::ffff:a.b.c.d; collapse them so a
// plain IPv4 allowlist entry keeps matching.
function peerIdentity(text) {
  const raw = String(text || '').trim();
  if (!raw) return null;
  const zoneIndex = raw.indexOf('%');
  const withoutZone = zoneIndex >= 0 ? raw.slice(0, zoneIndex) : raw;
  const v4 = parseIpv4ToBigInt(withoutZone);
  if (v4 !== null) return { family: 4, bits: 32, value: v4 };
  const v6 = parseIpv6ToBigInt(withoutZone);
  if (v6 === null) return null;
  if ((v6 >> 32n) === 0xffffn) return { family: 4, bits: 32, value: v6 & 0xffffffffn };
  return { family: 6, bits: 128, value: v6 };
}

function isLoopbackAddress(text) {
  const identity = peerIdentity(text);
  if (!identity) return false;
  if (identity.family === 4) return (identity.value >> 24n) === 127n;
  return identity.value === 1n;
}

function parseAllowEntry(text) {
  const raw = String(text || '').trim();
  if (!raw) return null;
  if (raw === '*') return { kind: 'any', text: raw };
  const parts = raw.split('/');
  if (parts.length > 2) return null;
  const identity = peerIdentity(parts[0]);
  if (!identity) return null;
  const bits = parts.length === 2 ? Number(parts[1]) : identity.bits;
  if (!Number.isInteger(bits) || bits < 0 || bits > identity.bits) return null;
  const shift = BigInt(identity.bits - bits);
  const mask = bits === 0 ? 0n : ((1n << BigInt(bits)) - 1n) << shift;
  return {
    kind: 'cidr',
    family: identity.family,
    bits: identity.bits,
    mask,
    value: identity.value & mask,
    text: raw,
  };
}

function parseAllowList(text) {
  const entries = [];
  const invalid = [];
  for (const token of String(text || '').split(/[,\s]+/).filter(Boolean)) {
    const entry = parseAllowEntry(token);
    if (entry) entries.push(entry);
    else invalid.push(token);
  }
  return { entries, invalid };
}

function isPeerAllowed(peerText, entries) {
  const identity = peerIdentity(peerText);
  if (!identity) return false;
  for (const entry of entries) {
    if (entry.kind === 'any') return true;
    if (entry.family !== identity.family) continue;
    if ((identity.value & entry.mask) === entry.value) return true;
  }
  return false;
}

function extractRequestToken(headers) {
  const direct = headers?.['x-zcr521-bridge-token'];
  if (typeof direct === 'string' && direct.trim()) return direct.trim();
  const authorization = headers?.authorization;
  if (typeof authorization === 'string') {
    const match = /^Bearer\s+(.+)$/i.exec(authorization.trim());
    if (match) return match[1].trim();
  }
  return '';
}

// Compare digests so the comparison cost does not depend on the candidate's
// length or on how many leading characters match.
function tokenMatches(provided, expected) {
  if (!expected) return false;
  if (!provided) return false;
  const a = crypto.createHash('sha256').update(String(provided)).digest();
  const b = crypto.createHash('sha256').update(String(expected)).digest();
  return crypto.timingSafeEqual(a, b);
}
/* ------------------------------------------------------------------ *
 * Small utilities
 * ------------------------------------------------------------------ */

function envFlag(env, name, fallback) {
  const raw = env[name];
  if (raw === undefined || raw === null || String(raw).trim() === '') return fallback;
  return !['0', 'false', 'no', 'off'].includes(String(raw).trim().toLowerCase());
}

function quotePs(value) {
  return `'${String(value).replaceAll("'", "''")}'`;
}

function findPwsh(env) {
  const candidates = [
    env.ZCR521_PWSH,
    'C:\\Users\\hxie7\\.cache\\codex-runtimes\\codex-primary-runtime\\dependencies\\native\\powershell\\pwsh.exe',
    'C:\\Program Files\\PowerShell\\7\\pwsh.exe',
    'pwsh.exe',
  ].filter(Boolean);
  return candidates.find((candidate) => candidate === 'pwsh.exe' || fs.existsSync(candidate)) || 'pwsh.exe';
}

function findAdb(env) {
  const candidates = [
    env.ZCR521_ADB,
    'D:\\Apps\\AndroidPlatformTools\\platform-tools\\adb.exe',
    'adb.exe',
  ].filter(Boolean);
  return candidates.find((candidate) => candidate === 'adb.exe' || fs.existsSync(candidate)) || 'adb.exe';
}

function isTransientProxyError(error) {
  const code = String(error?.code || '').toUpperCase();
  return ['ECONNRESET', 'EPIPE', 'ECONNABORTED', 'ERR_STREAM_PREMATURE_CLOSE'].includes(code)
    || /socket hang up|connection reset/i.test(String(error?.message || error));
}

function sendError(res, status, message) {
  if (res.headersSent) {
    res.destroy();
    return;
  }
  const body = JSON.stringify({ error: message });
  res.writeHead(status, {
    'content-type': 'application/json; charset=utf-8',
    'content-length': Buffer.byteLength(body),
    'cache-control': 'no-store',
    'retry-after': '3',
  });
  res.end(body);
}

function sendJson(res, status, payload, extraHeaders = {}) {
  if (res.headersSent) {
    res.destroy();
    return;
  }
  const body = JSON.stringify(payload);
  res.writeHead(status, {
    'content-type': 'application/json; charset=utf-8',
    'content-length': Buffer.byteLength(body),
    'cache-control': 'no-store',
    ...extraHeaders,
  });
  res.end(body);
}

function readRequestBody(req, maxBytes = 1024 * 1024) {
  return new Promise((resolve, reject) => {
    let size = 0;
    const chunks = [];
    let settled = false;
    const fail = (error) => {
      if (settled) return;
      settled = true;
      reject(error);
    };
    req.on('data', (chunk) => {
      if (settled) return;
      size += chunk.length;
      if (size > maxBytes) {
        fail(new Error(`request body exceeds ${maxBytes} bytes`));
        req.destroy();
        return;
      }
      chunks.push(chunk);
    });
    req.on('end', () => {
      if (settled) return;
      settled = true;
      resolve(Buffer.concat(chunks).toString('utf8'));
    });
    req.on('aborted', () => fail(new Error('request aborted')));
    req.on('error', fail);
  });
}

function jsonRpcResult(id, result) {
  return { jsonrpc: '2.0', id: id ?? null, result };
}

function jsonRpcError(id, code, message, data = undefined) {
  const error = { code, message };
  if (data !== undefined) error.data = data;
  return { jsonrpc: '2.0', id: id ?? null, error };
}

function probeTcp(host, port, timeoutMs) {
  return new Promise((resolve) => {
    const socket = new net.Socket();
    let settled = false;
    const finish = (ok, error) => {
      if (settled) return;
      settled = true;
      socket.destroy();
      resolve({ ok, error: error || null });
    };
    socket.setTimeout(timeoutMs);
    socket.once('connect', () => finish(true));
    socket.once('timeout', () => finish(false, new Error(`connect timeout after ${timeoutMs} ms`)));
    socket.once('error', (error) => finish(false, error));
    try {
      socket.connect(port, host);
    } catch (error) {
      finish(false, error);
    }
  });
}

/* ------------------------------------------------------------------ *
 * Configuration
 * ------------------------------------------------------------------ */

function loadConfig(env = process.env) {
  const transportMode = String(env.ZCR521_TRANSPORT || 'softap').trim().toLowerCase();
  if (!TRANSPORT_MODES.includes(transportMode)) {
    throw new Error(`Invalid ZCR521_TRANSPORT: ${transportMode}; expected softap, lan, usb, or auto`);
  }

  const config = {
    transportMode,
    host: env.ZCR521_BRIDGE_HOST || '127.0.0.1',
    listenPort: Number(env.ZCR521_BRIDGE_PORT || 5323),
    phonePort: Number(env.ZCR521_PHONE_PORT || 5322),
    usbForwardPort: Number(env.ZCR521_USB_FORWARD_PORT || 5324),
    usbFallbackEnabled: envFlag(env, 'ZCR521_USB_FALLBACK_ENABLED', true),
    ssid: env.ZCR521_SOFTAP_SSID || 'REDMI K80 Pro',
    softapResolver: env.ZCR521_SOFTAP_RESOLVER || path.join(root, 'membridge', 'lifecycle', 'softap-discovery.ps1'),
    lanResolver: env.ZCR521_LAN_RESOLVER || path.join(root, 'lan-discovery.ps1'),
    lanHost: String(env.ZCR521_LAN_HOST || '').trim(),
    lanHosts: [...new Set([
      ...String(env.ZCR521_LAN_HOSTS || '').split(/[\s,]+/).map((value) => value.trim()).filter(Boolean),
      ...[String(env.ZCR521_LAN_HOST || '').trim()].filter(Boolean),
    ])],
    lanSource: String(env.ZCR521_LAN_SOURCE || '').trim(),
    lanAllowRouted: envFlag(env, 'ZCR521_LAN_ALLOW_ROUTED', false),
    lanProbeEnabled: envFlag(env, 'ZCR521_LAN_PROBE_ENABLED', true),
    lanProbeTimeoutMs: Math.max(200, Number(env.ZCR521_LAN_PROBE_TIMEOUT_MS || 1500)),
    adbSerial: env.ZCR521_ADB_SERIAL || '',
    adbPath: env.ZCR521_ADB || '',
    pwsh: env.ZCR521_PWSH || '',
    cacheMs: Math.max(3000, Number(env.ZCR521_ENDPOINT_CACHE_MS || 30000)),
    maintenanceMs: Math.max(5000, Number(env.ZCR521_MAINTENANCE_MS || 5000)),
    resolveAttempts: Math.max(1, Math.min(4, Number(env.ZCR521_RESOLVE_ATTEMPTS || 1))),
    staleMaxMs: Math.max(0, Number(env.ZCR521_ENDPOINT_STALE_MAX_MS || 15000)),
    resolveFailureCacheMs: Math.max(1000, Number(env.ZCR521_RESOLVE_FAILURE_CACHE_MS || 3000)),
    token: String(env.ZCR521_BRIDGE_TOKEN || ''),
    gatewayMcpPath: String(env.ZCR521_GATEWAY_MCP_PATH || '/mcp-gateway').trim() || '/mcp-gateway',
    gatewayBodyMaxBytes: Math.max(16 * 1024, Number(env.ZCR521_GATEWAY_BODY_MAX_BYTES || 1024 * 1024)),
    mcpBodyMaxBytes: Math.max(16 * 1024, Number(env.ZCR521_MCP_BODY_MAX_BYTES || 1024 * 1024)),
    feedLauncher: String(env.ZCR521_FEED_LAUNCHER || 'D:\DeltaForce_Reverse\dfm_l3\start_l3_auto.work.ps1'),
    feedWorkdir: String(env.ZCR521_FEED_WORKDIR || 'D:\DeltaForce_Reverse\dfm_l3'),
    feedStatusPattern: String(env.ZCR521_FEED_STATUS_PATTERN || 'esp_hud_feed\.py'),
    deviceOverlayControl: String(env.ZCR521_DEVICE_OVERLAY_CONTROL || '/data/adb/dfm-esp/overlay-control.sh'),
    deviceProductctl: String(env.ZCR521_DEVICE_PRODUCTCTL || '/data/vendor/membridge/bin/membridge-productctl'),
    firewallHook: String(env.ZCR521_FIREWALL_HOOK || '').trim(),
    firewallHookTimeoutMs: Math.max(1000, Number(env.ZCR521_FIREWALL_HOOK_TIMEOUT_MS || 15000)),
    // Fixtures exist so resolver and transport logic can be exercised offline.
    // Their presence is logged loudly because it is never a production setup.
    softapDiscoveryFixture: env.ZCR521_SOFTAP_DISCOVERY_FIXTURE || '',
    lanDiscoveryFixture: env.ZCR521_LAN_DISCOVERY_FIXTURE || '',
    adbFixture: env.ZCR521_ADB_FIXTURE || '',
    lanProbeFixture: env.ZCR521_LAN_PROBE_FIXTURE || '',
  };

  if (![config.listenPort, config.phonePort, config.usbForwardPort]
    .every((value) => Number.isInteger(value) && value > 0 && value <= 65535)) {
    throw new Error('Bridge, phone, and USB forward ports must be integers in the range 1..65535');
  }
  if (config.listenPort === config.usbForwardPort) {
    throw new Error('ZCR521_USB_FORWARD_PORT must differ from ZCR521_BRIDGE_PORT');
  }

  if (config.lanHost && !isPrivateIpv4(config.lanHost)) {
    throw new Error(`ZCR521_LAN_HOST must be a private unicast IPv4 address, got: ${config.lanHost}`);
  }
  for (const lanHost of config.lanHosts) {
    if (!isPrivateIpv4(lanHost)) {
      throw new Error(`ZCR521_LAN_HOSTS must contain only private unicast IPv4 addresses, got: ${lanHost}`);
    }
  }
  if (config.lanHost && !config.lanHosts.includes(config.lanHost)) {
    throw new Error(`ZCR521_LAN_HOST must be included in ZCR521_LAN_HOSTS, got: ${config.lanHost}`);
  }
  if (config.lanSource && !isPrivateIpv4(config.lanSource)) {
    throw new Error(`ZCR521_LAN_SOURCE must be a private unicast IPv4 address, got: ${config.lanSource}`);
  }
  if (transportMode === 'lan' && !config.lanHost) {
    throw new Error('ZCR521_LAN_HOST is required when ZCR521_TRANSPORT=lan; LAN never guesses the phone address');
  }

  const allowText = String(env.ZCR521_BRIDGE_ALLOW || '').trim();
  const parsedAllow = parseAllowList(allowText);
  if (parsedAllow.invalid.length > 0) {
    throw new Error(`ZCR521_BRIDGE_ALLOW contains invalid entries: ${parsedAllow.invalid.join(', ')}`);
  }
  const hostIsLoopback = isLoopbackAddress(config.host);
  if (!hostIsLoopback && parsedAllow.entries.length === 0) {
    throw new Error(
      `ZCR521_BRIDGE_HOST=${config.host} is not loopback; set ZCR521_BRIDGE_ALLOW to the peer addresses or `
      + 'subnets allowed to reach this bridge (for example 192.168.1.0/24), or keep the bridge on 127.0.0.1',
    );
  }
  config.allow = {
    explicit: parsedAllow.entries.length > 0,
    text: parsedAllow.entries.length > 0 ? allowText : LOOPBACK_ALLOW.join(','),
    entries: parsedAllow.entries.length > 0
      ? parsedAllow.entries
      : parseAllowList(LOOPBACK_ALLOW.join(',')).entries,
  };
  config.hostIsLoopback = hostIsLoopback;

  config.fixtures = Object.entries({
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: config.softapDiscoveryFixture,
    ZCR521_LAN_DISCOVERY_FIXTURE: config.lanDiscoveryFixture,
    ZCR521_ADB_FIXTURE: config.adbFixture,
    ZCR521_LAN_PROBE_FIXTURE: config.lanProbeFixture,
  }).filter(([, value]) => Boolean(value)).map(([name, value]) => `${name}=${value}`);

  // MemBridge data-plane repair stays SoftAP-scoped. The repair helper rewrites
  // the SoftAP peer/runtime/commit set, which is not the LAN link, so a LAN
  // endpoint must never trigger it.
  config.repair = {
    enabled: envFlag(env, 'ZCR521_MEMBRIDGE_REPAIR_ENABLED', true),
    script: env.ZCR521_MEMBRIDGE_REPAIR_SCRIPT || 'D:\\DeltaForce_Reverse\\dfm_l3\\tools\\softap_path_repair.py',
    client: env.ZCR521_MEMBRIDGE_CLIENT || 'D:\\Neno-Ksu-GKI\\tools\\membridge\\membridge_client.py',
    python: env.ZCR521_MEMBRIDGE_PYTHON || 'D:\\Apps\\Python312\\python.exe',
    deviceId: env.ZCR521_MEMBRIDGE_DEVICE_ID || '479dd1a7',
    probeIntervalMs: Math.max(5000, Number(env.ZCR521_MEMBRIDGE_PROBE_INTERVAL_MS || 10000)),
    cooldownMs: Math.max(10000, Number(env.ZCR521_MEMBRIDGE_REPAIR_COOLDOWN_MS || 60000)),
    busyGuardEnabled: envFlag(env, 'ZCR521_MEMBRIDGE_BUSY_GUARD_ENABLED', true),
    netstatFixture: env.ZCR521_NETSTAT_FIXTURE || '',
  };

  return config;
}
/* ------------------------------------------------------------------ *
 * Bridge instance
 * ------------------------------------------------------------------ */

function createBridge(config) {
  const state = {
    cachedEndpoint: null,
    cachedUntil: 0,
    cachedAt: 0,
    resolving: null,
    resolveFailureUntil: 0,
    resolveFailure: null,
    loggedEndpoint: null,
    loggedUnavailable: false,
    lastResolveMs: null,
    lastLanResolveMs: null,
    repairInFlight: null,
    lastRepairProbeAt: 0,
    repairCooldownUntil: 0,
    maintenanceInFlight: null,
    membridgeBusyLogged: false,
    firewallHookResult: null,
    listenError: null,
    linkState: 'unknown',
    lastTransitionAt: null,
    lastLinkError: null,
    lastRecovery: null,
    recoveryInFlight: null,
    feedStartInFlight: null,
    deniedPeers: new Set(),
    metrics: {
      softapResolverSpawns: 0,
      lanResolverSpawns: 0,
      lanProbeFailures: 0,
      refreshFailures: 0,
      proxyErrors: 0,
      transientProxyErrors: 0,
      repairProbes: 0,
      repairRuns: 0,
      repairBusySkips: 0,
      deniedRequests: 0,
      tokenRejections: 0,
      mcpRecoveryAttempts: 0,
      mcpRecoverySuccesses: 0,
      mcpRecoveryFailures: 0,
      mcpOrphanRecoveries: 0,
      mcpRecoveryReplays: 0,
    },
  };
  const upstreamAgent = new http.Agent({
    keepAlive: true, keepAliveMsecs: 1000, maxSockets: 64, maxFreeSockets: 8,
  });
  const pwsh = findPwsh({ ZCR521_PWSH: config.pwsh });

  function log(message) {
    console.log(`${LOG_PREFIX} ${message}`);
  }

  function logError(message) {
    console.error(`${LOG_PREFIX} ${message}`);
  }

  /* ---------------- resolvers ---------------- */

  async function runResolverJson({ script, fixture, command, metricKey, timeoutMs = 10000 }) {
    if (metricKey) state.metrics[metricKey] += 1;
    const started = Date.now();
    let stdout = '';
    let execError = null;
    try {
      if (fixture) {
        stdout = fs.readFileSync(fixture, 'utf8');
      } else {
        ({ stdout } = await execFileAsync(pwsh, [
          '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', command,
        ], { windowsHide: true, timeout: timeoutMs, maxBuffer: 1024 * 1024 }));
      }
    } catch (error) {
      // A resolver that cannot prove its invariant still reports the failed
      // reason as JSON on stdout and exits non-zero. Keep that verdict: the
      // bare "Command failed" text would hide which invariant broke.
      execError = error;
      stdout = typeof error?.stdout === 'string' ? error.stdout : '';
    } finally {
      const elapsed = Date.now() - started;
      if (metricKey === 'softapResolverSpawns') state.lastResolveMs = elapsed;
      if (metricKey === 'lanResolverSpawns') state.lastLanResolveMs = elapsed;
    }
    const text = String(stdout || '').trim();
    let record = null;
    try {
      record = JSON.parse(text);
    } catch {
      record = null;
    }
    if (!record) {
      if (execError) throw execError;
      throw new Error(`${script} returned non-JSON output: ${text.slice(-200)}`);
    }
    // A non-zero exit that nevertheless claims success must never be upgraded
    // into a usable endpoint.
    if (execError && record.ok === true) {
      throw new Error(`${script} exited non-zero while reporting ok=true: ${execError.message || execError}`);
    }
    return record;
  }

  async function resolveSoftapEndpoint() {
    const command = [
      '$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new()',
      'chcp 437 *> $null',
      `& ${quotePs(config.softapResolver)} -Command resolve -Ssid ${quotePs(config.ssid)} -ResolveAttempts ${config.resolveAttempts}`,
    ].join('; ');
    const record = await runResolverJson({
      script: config.softapResolver,
      fixture: config.softapDiscoveryFixture,
      command,
      metricKey: 'softapResolverSpawns',
    });
    if (record.ok !== true || record.transport !== 'softap' || !isPrivateIpv4(record.gateway)) {
      throw new Error(record.reason || 'SoftAP resolver returned no private gateway');
    }
    return {
      transport: 'softap',
      host: record.gateway,
      source: record.source,
      port: config.phonePort,
      target: `${record.gateway}:${config.phonePort}`,
      health: { ssid: config.ssid, gateway: record.gateway, source: record.source, port: config.phonePort },
    };
  }

  async function probePhone(host, port) {
    if (config.lanProbeFixture) {
      let text = '';
      try {
        text = fs.readFileSync(config.lanProbeFixture, 'utf8').trim();
      } catch (error) {
        return { ok: false, error: new Error(`probe fixture unreadable: ${error.message}`) };
      }
      if (text.toLowerCase() === 'ok') return { ok: true, error: null };
      return { ok: false, error: new Error(text || 'probe fixture reported failure') };
    }
    return probeTcp(host, port, config.lanProbeTimeoutMs);
  }

  async function resolveLanEndpoint() {
    const candidates = config.lanHosts;
    if (candidates.length === 0) throw new Error('ZCR521_LAN_HOST is not set');
    const errors = [];
    for (const lanHost of candidates) {
      try {
        const args = ['-Command', 'resolve', '-Host', quotePs(lanHost)];
        if (config.lanSource) args.push('-Source', quotePs(config.lanSource));
        if (config.lanAllowRouted) args.push('-AllowRouted');
        args.push('-ResolveAttempts', String(config.resolveAttempts));
        const command = [
          '$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new()',
          'chcp 437 *> $null',
          `& ${quotePs(config.lanResolver)} ${args.join(' ')}`,
        ].join('; ');
        const record = await runResolverJson({
          script: config.lanResolver,
          fixture: config.lanDiscoveryFixture,
          command,
          metricKey: 'lanResolverSpawns',
        });
        if (record.ok !== true || record.transport !== 'lan' || !isPrivateIpv4(record.host)) {
          throw new Error(record.reason || 'LAN resolver returned no private host');
        }
        if (record.source && !isPrivateIpv4(record.source)) {
          throw new Error(`LAN resolver returned a non-private source address: ${record.source}`);
        }
        if (config.lanProbeEnabled) {
          const probe = await probePhone(record.host, config.phonePort);
          if (!probe.ok) {
            state.metrics.lanProbeFailures += 1;
            throw new Error(`reachability probe ${record.host}:${config.phonePort} failed: ${probe.error?.message || probe.error}`);
          }
        }
        return {
          transport: 'lan',
          host: record.host,
          source: record.source || null,
          port: config.phonePort,
          target: `${record.host}:${config.phonePort}`,
          health: {
            lan_host: record.host,
            source: record.source || null,
            adapter: record.adapter || null,
            ifindex: record.ifindex ?? null,
            prefix_length: record.prefix_length ?? null,
            on_link: record.on_link ?? null,
            port: config.phonePort,
          },
        };
      } catch (error) {
        errors.push(`${lanHost}: ${error.message || error}`);
      }
    }
    if (errors.length === 1) {
      const only = errors[0];
      throw new Error(only.replace(/^[^:]+:\s*/, ''));
    }
    throw new Error(`LAN candidates exhausted: ${errors.join('; ')}`);
  }

  async function resolveUsbEndpoint() {
    const adb = findAdb({ ZCR521_ADB: config.adbPath });
    let stdout;
    if (config.adbFixture) {
      stdout = fs.readFileSync(config.adbFixture, 'utf8');
    } else {
      ({ stdout } = await execFileAsync(adb, ['devices', '-l'], {
        windowsHide: true, timeout: 10000, maxBuffer: 1024 * 1024,
      }));
    }
    const devices = String(stdout).split(/\r?\n/)
      .map((line) => line.trim())
      .filter((line) => line && !line.startsWith('List of devices'))
      .map((line) => {
        const fields = line.split(/\s+/);
        return { serial: fields[0], state: fields[1] || '' };
      })
      .filter((device) => device.state === 'device');

    let device;
    if (config.adbSerial) {
      device = devices.find((candidate) => candidate.serial === config.adbSerial);
      if (!device) throw new Error(`ADB device ${config.adbSerial} is not connected or authorized`);
    } else {
      const usbDevices = devices.filter((candidate) => !/:\d+$/.test(candidate.serial));
      if (usbDevices.length === 0) throw new Error('No authorized USB ADB device found');
      if (usbDevices.length > 1) throw new Error('Multiple USB ADB devices found; set ZCR521_ADB_SERIAL');
      device = usbDevices[0];
    }

    // Fixture mode never touches a real device, so no forward is installed.
    if (!config.adbFixture) {
      await execFileAsync(adb, [
        '-s', device.serial, 'forward', `tcp:${config.usbForwardPort}`, `tcp:${config.phonePort}`,
      ], { windowsHide: true, timeout: 10000, maxBuffer: 1024 * 1024 });
    }

    return {
      transport: 'usb-adb',
      host: '127.0.0.1',
      port: config.usbForwardPort,
      target: `ADB ${device.serial} tcp:${config.usbForwardPort}->tcp:${config.phonePort}`,
      health: { device: device.serial, localPort: config.usbForwardPort, phonePort: config.phonePort },
    };
  }

  function transportLegs() {
    if (config.transportMode !== 'auto') return [config.transportMode];
    return config.usbFallbackEnabled ? AUTO_LEGS : AUTO_LEGS.filter((leg) => leg !== 'usb');
  }

  function setLinkState(next, error = null) {
    if (state.linkState !== next || error) {
      state.linkState = next;
      state.lastTransitionAt = new Date().toISOString();
    }
    state.lastLinkError = error ? String(error.message || error) : null;
  }

  async function recoverLink({ repair = true } = {}) {
    if (state.recoveryInFlight) return state.recoveryInFlight;
    state.recoveryInFlight = (async () => {
      setLinkState('probing');
      state.cachedEndpoint = null;
      state.cachedAt = 0;
      state.cachedUntil = 0;
      state.resolveFailureUntil = 0;
      state.resolveFailure = null;
      try {
        const endpoint = await refreshEndpoint();
        if (repair && endpoint.transport === 'softap') {
          await repairMembridge(endpoint, 'gateway-recover');
        }
        state.lastRecovery = { ok: true, at: new Date().toISOString(), transport: endpoint.transport, target: endpoint.target };
        setLinkState('ready');
        return { ok: true, endpoint, health: healthPayload(true) };
      } catch (error) {
        state.lastRecovery = { ok: false, at: new Date().toISOString(), error: String(error.message || error) };
        setLinkState('offline', error);
        return { ok: false, error: String(error.message || error), health: healthPayload(true) };
      } finally {
        state.recoveryInFlight = null;
      }
    })();
    return state.recoveryInFlight;
  }

  async function refreshEndpoint() {
    if (state.resolving) return state.resolving;
    state.resolving = (async () => {
      try {
        setLinkState('probing');
        const errors = [];
        let endpoint = null;
        for (const leg of transportLegs()) {
          if (leg === 'lan' && !config.lanHost) {
            errors.push(`${LEG_LABEL.lan}: ZCR521_LAN_HOST is not set`);
            continue;
          }
          try {
            if (leg === 'softap') endpoint = await resolveSoftapEndpoint();
            else if (leg === 'lan') endpoint = await resolveLanEndpoint();
            else endpoint = await resolveUsbEndpoint();
          } catch (error) {
            errors.push(`${LEG_LABEL[leg]}: ${error.message || error}`);
            continue;
          }
          if (endpoint) break;
        }
        if (!endpoint) throw new Error(errors.join('; ') || 'No transport is enabled');
        state.cachedEndpoint = endpoint;
        state.cachedAt = Date.now();
        state.cachedUntil = state.cachedAt + config.cacheMs;
        state.resolveFailureUntil = 0;
        state.resolveFailure = null;
        setLinkState('ready');
        return endpoint;
      } catch (error) {
        state.metrics.refreshFailures += 1;
        state.resolveFailure = error instanceof Error ? error : new Error(String(error));
        state.resolveFailureUntil = Date.now() + config.resolveFailureCacheMs;
        setLinkState('offline', state.resolveFailure);
        throw state.resolveFailure;
      } finally {
        state.resolving = null;
      }
    })();
    return state.resolving;
  }

  async function resolveEndpoint() {
    const now = Date.now();
    if (state.cachedEndpoint && now < state.cachedUntil) return state.cachedEndpoint;

    // Keep a recently verified endpoint serving while discovery refreshes in the
    // background. A real proxy error clears it immediately, so stale service is
    // bounded and does not mask a broken route indefinitely.
    if (state.cachedEndpoint && state.cachedAt > 0
      && now - state.cachedAt <= config.cacheMs + config.staleMaxMs) {
      // A failed refresh must not strand a still-recent last-good endpoint.
      // Keep serving it inside staleMaxMs; a real upstream error clears the
      // cache in proxy(), while the next maintenance tick retries discovery.
      if (!state.resolveFailure || now >= state.resolveFailureUntil) {
        void refreshEndpoint().catch(() => {});
      }
      return state.cachedEndpoint;
    }

    if (state.resolveFailure && now < state.resolveFailureUntil) throw state.resolveFailure;
    return refreshEndpoint();
  }
  /* ---------------- MemBridge repair (SoftAP only) ---------------- */

  function currentCredentialStore() {
    const localAppData = process.env.LOCALAPPDATA;
    if (!localAppData) throw new Error('LOCALAPPDATA is unavailable');
    const deviceRoot = path.join(localAppData, 'Neno', 'MemBridge', 'devices', config.repair.deviceId);
    const statePath = path.join(deviceRoot, 'state.json');
    const fileState = JSON.parse(fs.readFileSync(statePath, 'utf8'));
    const generation = String(fileState.current || '').trim();
    if (!generation || !/^[A-Za-z0-9._-]+$/.test(generation)) {
      throw new Error(`credential generation is missing for device ${config.repair.deviceId}`);
    }
    const store = path.join(deviceRoot, 'generations', generation, 'host.mbcred');
    if (!fs.existsSync(store)) throw new Error(`credential store is missing: ${store}`);
    return store;
  }

  async function hasEstablishedMembridgeSession(endpoint) {
    if (!config.repair.busyGuardEnabled) return false;
    let stdout;
    if (config.repair.netstatFixture) {
      stdout = fs.readFileSync(config.repair.netstatFixture, 'utf8');
    } else {
      ({ stdout } = await execFileAsync('netstat.exe', ['-ano', '-p', 'tcp'], {
        windowsHide: true,
        timeout: 2500,
        maxBuffer: 4 * 1024 * 1024,
      }));
    }
    const localPrefix = `${endpoint.source}:`;
    const remote = `${endpoint.host}:${MEMBRIDGE_PORT}`;
    const activeStates = new Set([
      'SYN_SENT', 'SYN_RECEIVED', 'ESTABLISHED', 'FIN_WAIT_1',
      'FIN_WAIT_2', 'CLOSE_WAIT', 'CLOSING', 'LAST_ACK',
    ]);
    return stdout.split(/\r?\n/).some((line) => {
      const fields = line.trim().split(/\s+/);
      return fields.length >= 4
        && fields[0].toUpperCase() === 'TCP'
        && fields[1].startsWith(localPrefix)
        && fields[2] === remote
        && activeStates.has(fields[3].toUpperCase());
    });
  }

  async function probeMembridge(endpoint) {
    if (endpoint.transport !== 'softap' || !endpoint.source) {
      throw new Error('SoftAP endpoint has no source address');
    }
    const store = currentCredentialStore();
    const args = [
      config.repair.client,
      '--protocol-version', '2',
      '--host', endpoint.host,
      '--port', String(MEMBRIDGE_PORT),
      '--source-address', endpoint.source,
      '--credential-store', store,
      'info',
    ];
    state.metrics.repairProbes += 1;
    const result = await execFileAsync(config.repair.python, args, {
      windowsHide: true,
      timeout: 7000,
      maxBuffer: 1024 * 1024,
    });
    const text = `${result.stdout || ''}\n${result.stderr || ''}`;
    if (!/daemon=3\s+protocol=2\b/.test(text)) {
      throw new Error(`unexpected MemBridge INFO: ${text.trim().slice(-500)}`);
    }
    return text.trim();
  }

  async function repairMembridge(endpoint, reason) {
    if (!config.repair.enabled || endpoint.transport !== 'softap') return;
    const now = Date.now();
    if (state.repairInFlight || now < state.repairCooldownUntil
      || now - state.lastRepairProbeAt < config.repair.probeIntervalMs) return;
    state.lastRepairProbeAt = now;
    state.repairInFlight = (async () => {
      let activeSession;
      try {
        activeSession = await hasEstablishedMembridgeSession(endpoint);
      } catch (guardError) {
        // The passive guard failing must never authorize an intrusive repair.
        logError(`MemBridge active-session guard unavailable; INFO/repair skipped: ${guardError.message || guardError}`);
        return;
      }
      if (activeSession) {
        state.metrics.repairBusySkips += 1;
        if (!state.membridgeBusyLogged) {
          log(`MemBridge active session detected at ${endpoint.host}:${MEMBRIDGE_PORT}; intrusive INFO/repair skipped`);
        }
        state.membridgeBusyLogged = true;
        return;
      }
      if (state.membridgeBusyLogged) {
        log('MemBridge active session released; periodic INFO probe resumed');
      }
      state.membridgeBusyLogged = false;
      try {
        await probeMembridge(endpoint);
        state.repairCooldownUntil = 0;
        return;
      } catch (probeError) {
        // Close the enumerate->connect TOCTOU window: Feed may have acquired
        // the single device session after the first passive check.
        try {
          if (await hasEstablishedMembridgeSession(endpoint)) {
            state.metrics.repairBusySkips += 1;
            state.membridgeBusyLogged = true;
            log(`MemBridge session became active during INFO; repair skipped: ${probeError.message || probeError}`);
            return;
          }
        } catch (guardError) {
          logError(`MemBridge active-session recheck unavailable; repair skipped: ${guardError.message || guardError}`);
          return;
        }
        logError(`MemBridge INFO failed; refreshing SoftAP endpoint before bounded repair: ${probeError.message || probeError}`);
        try {
          // This is an explicit recovery refresh, not a normal request-path
          // lookup. Bypass the negative cache, but preserve the last-good
          // endpoint until discovery atomically publishes a replacement.
          state.resolveFailureUntil = 0;
          state.resolveFailure = null;
          endpoint = await refreshEndpoint();
        } catch (refreshError) {
          logError(`SoftAP endpoint refresh failed: ${refreshError.message || refreshError}`);
          state.repairCooldownUntil = Date.now() + config.repair.cooldownMs;
          return;
        }
      }
      // The refresh above can legitimately land on a non-SoftAP leg; the repair
      // helper only rewrites the SoftAP path, so stop here in that case.
      if (endpoint.transport !== 'softap') return;
      if (!fs.existsSync(config.repair.script)) {
        logError(`MemBridge repair helper missing: ${config.repair.script}`);
        state.repairCooldownUntil = Date.now() + config.repair.cooldownMs;
        return;
      }
      try {
        state.metrics.repairRuns += 1;
        const store = currentCredentialStore();
        const args = [
          config.repair.script,
          '--credential-store', store,
          '--device-id', config.repair.deviceId,
          '--mcp-url', `http://${endpoint.host}:${config.phonePort}/mcp`,
          '--wait-seconds', '45',
        ];
        const result = await execFileAsync(config.repair.python, args, {
          windowsHide: true,
          timeout: 70000,
          maxBuffer: 2 * 1024 * 1024,
        });
        const lines = `${result.stdout || ''}`.split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
        const jsonLine = [...lines].reverse().find((line) => line.startsWith('{'));
        if (jsonLine) {
          const summary = JSON.parse(jsonLine);
          log(`MemBridge repair action=${summary.action || 'unknown'} reason=${summary.reason || reason} endpoint=${summary.gateway || endpoint.host}:${MEMBRIDGE_PORT} source=${summary.source || endpoint.source}`);
        } else {
          log(`MemBridge repair completed: ${lines.slice(-2).join(' | ')}`);
        }
        const verified = await probeMembridge(endpoint);
        log(`MemBridge INFO recovered: ${verified}`);
        state.repairCooldownUntil = 0;
      } catch (error) {
        logError(`MemBridge repair failed: ${error.message || error}`);
        state.repairCooldownUntil = Date.now() + config.repair.cooldownMs;
      }
    })().finally(() => {
      state.repairInFlight = null;
    });
    await state.repairInFlight;
  }

  /* ---------------- stack manager ---------------- */

  function parseMcpEnvelope(text) {
    const raw = String(text || '').trim();
    const candidates = [];
    if (raw.startsWith('{') || raw.startsWith('[')) candidates.push(raw);
    for (const line of raw.split(/\r?\n/)) {
      if (line.startsWith('data: ')) candidates.push(line.slice(6).trim());
    }
    let last = null;
    for (const candidate of candidates) {
      try {
        const parsed = JSON.parse(candidate);
        if (parsed && typeof parsed === 'object') last = parsed;
      } catch {
        // MCP SSE may contain comments/keep-alives; skip non-JSON lines.
      }
    }
    if (!last) throw new Error(`device MCP returned no JSON-RPC envelope: ${raw.slice(-300)}`);
    if (last.error) throw new Error(last.error.message || JSON.stringify(last.error));
    return last.result;
  }

  async function callDeviceMcp(endpoint, method, params = {}, id = 1) {
    const url = `http://${endpoint.host}:${endpoint.port}/mcp`;
    const headers = {
      accept: 'application/json, text/event-stream',
      'content-type': 'application/json',
    };
    const initResponse = await fetch(url, {
      method: 'POST',
      headers,
      body: JSON.stringify({
        jsonrpc: '2.0',
        id,
        method: 'initialize',
        params: {
          protocolVersion: '2025-03-26',
          capabilities: {},
          clientInfo: { name: 'zcr521-mcp-gateway', version: '1.0.0' },
        },
      }),
      signal: AbortSignal.timeout(8000),
    });
    const session = initResponse.headers.get('mcp-session-id');
    parseMcpEnvelope(await initResponse.text());
    if (!session) throw new Error('device MCP initialize did not return Mcp-Session-Id');
    const requestHeaders = { ...headers, 'mcp-session-id': session };
    const response = await fetch(url, {
      method: 'POST',
      headers: requestHeaders,
      body: JSON.stringify({ jsonrpc: '2.0', id: id + 1, method, params }),
      signal: AbortSignal.timeout(15000),
    });
    return parseMcpEnvelope(await response.text());
  }

  async function callDeviceToolAt(endpoint, name, argumentsValue = {}) {
    const result = await callDeviceMcp(endpoint, 'tools/call', {
      name,
      arguments: argumentsValue,
    }, 10);
    return {
      endpoint: { transport: endpoint.transport, target: endpoint.target },
      result,
    };
  }

  async function callDeviceTool(name, argumentsValue = {}) {
    return callDeviceToolAt(await resolveEndpoint(), name, argumentsValue);
  }

  function unwrapDeviceTool(result) {
    const structured = result?.result?.structuredContent;
    if (structured !== undefined) return structured;
    const content = result?.result?.content;
    if (Array.isArray(content)) {
      const text = content.find((item) => item?.type === 'text')?.text;
      if (text) {
        try { return JSON.parse(text); } catch { return { text }; }
      }
    }
    return result?.result ?? result;
  }

  async function getFeedStatus() {
    const pwsh = findPwsh({ ZCR521_PWSH: config.pwsh });
    const command = `$rows=@(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | `
      + `Where-Object { $_.CommandLine -match ${quotePs(config.feedStatusPattern)} } | `
      + `Select-Object ProcessId,ParentProcessId,Name,CommandLine); `
      + `$rows | ConvertTo-Json -Compress`;
    try {
      const { stdout } = await execFileAsync(pwsh, [
        '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', command,
      ], { windowsHide: true, timeout: 5000, maxBuffer: 512 * 1024 });
      const text = String(stdout || '').trim();
      const rows = text ? JSON.parse(text) : [];
      const processes = Array.isArray(rows) ? rows : [rows];
      return { ok: true, running: processes.length > 0, processes };
    } catch (error) {
      return { ok: false, running: false, processes: [], error: String(error.message || error) };
    }
  }

  async function startFeed(args = {}) {
    if (!fs.existsSync(config.feedLauncher)) {
      return { ok: false, error: `Feed launcher missing: ${config.feedLauncher}` };
    }
    const current = await getFeedStatus();
    if (current.running) {
      let overlay = null;
      let overlayError = null;
      try {
        await deviceMembridgeReconcile();
        overlay = await deviceOverlay('coupled');
      } catch (error) {
        overlayError = String(error.message || error);
      }
      return {
        ok: true,
        already_running: true,
        ...current,
        overlay,
        ...(overlayError ? { overlay_error: overlayError } : {}),
      };
    }
    const feedArgs = [
      '-NoLogo', '-NoProfile', '-NonInteractive', '-WindowStyle', 'Hidden',
      '-File', config.feedLauncher,
    ];
    const transport = String(args.transport || '').trim().toLowerCase();
    if (['softap', 'lan'].includes(transport)) {
      feedArgs.push('-Transport', transport);
    } else if (state.cachedEndpoint?.transport === 'lan') {
      feedArgs.push('-Transport', 'lan');
    }
    const lanHost = String(args.lanHost || config.lanHost || '').trim();
    if (lanHost) feedArgs.push('-LanHost', lanHost);
    if (Number.isFinite(Number(args.duration))) {
      feedArgs.push('-Duration', String(Math.max(1, Math.trunc(Number(args.duration)))));
    }
    const child = spawn(findPwsh({ ZCR521_PWSH: config.pwsh }), feedArgs, {
      cwd: config.feedWorkdir,
      detached: true,
      windowsHide: true,
      stdio: 'ignore',
    });
    child.unref();
    let overlay = null;
    let overlayError = null;
    try {
      await deviceMembridgeReconcile();
      overlay = await deviceOverlay('coupled');
    } catch (error) {
      overlayError = String(error.message || error);
    }
    state.lastFeedStart = { ok: true, pid: child.pid, at: new Date().toISOString() };
    return {
      ...state.lastFeedStart,
      launcher: config.feedLauncher,
      overlay,
      ...(overlayError ? { overlay_error: overlayError } : {}),
    };
  }

  async function stopFeed() {
    const pwsh = findPwsh({ ZCR521_PWSH: config.pwsh });
    const command = `$rows=@(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | `
      + `Where-Object { $_.CommandLine -match ${quotePs(config.feedStatusPattern)} }); `
      + `foreach($p in $rows){ Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }; `
      + `@($rows | Select-Object ProcessId,CommandLine) | ConvertTo-Json -Compress`;
    let processes = [];
    let error = null;
    try {
      const { stdout } = await execFileAsync(pwsh, [
        '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', command,
      ], { windowsHide: true, timeout: 10000, maxBuffer: 512 * 1024 });
      const text = String(stdout || '').trim();
      const parsed = text ? JSON.parse(text) : [];
      processes = Array.isArray(parsed) ? parsed : [parsed];
    } catch (caught) {
      error = String(caught.message || caught);
    }
    let overlay = null;
    let overlayError = null;
    try {
      overlay = await deviceOverlay('stop');
    } catch (caught) {
      overlayError = String(caught.message || caught);
    }
    return {
      ok: !error,
      stopped: processes,
      overlay,
      ...(error ? { error } : {}),
      ...(overlayError ? { overlay_error: overlayError } : {}),
    };
  }

  async function deviceShellAt(endpoint, command, timeoutMs = 15000) {
    const call = await callDeviceToolAt(endpoint, 'zcr521_shell', {
      action: 'exec', identity: 'root', command, timeoutMs,
    });
    return { ...call, data: unwrapDeviceTool(call) };
  }

  async function deviceShell(command, timeoutMs = 15000) {
    return deviceShellAt(await resolveEndpoint(), command, timeoutMs);
  }

  async function deviceOverlayAt(endpoint, action) {
    const command = `${config.deviceOverlayControl} ${action}`;
    return deviceShellAt(endpoint, command, 15000);
  }

  async function deviceOverlay(action) {
    return deviceOverlayAt(await resolveEndpoint(), action);
  }

  async function deviceMembridgeReconcileAt(endpoint) {
    const command = `if [ -r /data/vendor/membridge/lan.config ]; then `
      + `${config.deviceProductctl} lan-apply-config; `
      + `else ${config.deviceProductctl} status; fi`;
    return deviceShellAt(endpoint, command, 30000);
  }

  function overlayStatusIsActive(result) {
    const stdout = String(result?.data?.stdout || '');
    return /^mode=standalone(?:\r?\n|$)/m.test(stdout) && /:27078(?:\s|$)/m.test(stdout);
  }

  function deviceToolSucceeded(result) {
    return result?.data?.success === true;
  }

  async function overlayTest(args = {}) {
    const holdMs = Math.min(30000, Math.max(0, Math.trunc(Number(args.hold_ms ?? 500)) || 0));
    // MCP session setup and a device-side productctl reconcile can take several
    // seconds. Keep the fallback lease long enough to cover that path, while
    // remaining bounded if the host disappears before the explicit release.
    const leaseSeconds = Math.min(300, Math.max(30, Math.ceil((holdMs + 5000) / 1000)));
    const endpoint = await resolveEndpoint();
    const beforeFeed = await getFeedStatus();
    const before = await deviceOverlayAt(endpoint, 'status');
    let reconcile = null;
    let started = null;
    let during = null;
    let released = null;
    let error = null;
    try {
      reconcile = await deviceMembridgeReconcileAt(endpoint);
      if (!deviceToolSucceeded(reconcile)) throw new Error('MemBridge reconcile command failed');
      started = await deviceOverlayAt(endpoint, `test ${leaseSeconds}`);
      if (!deviceToolSucceeded(started)) throw new Error('Overlay test start command failed');
      const deadline = Date.now() + 5000;
      do {
        during = await deviceOverlayAt(endpoint, 'status');
        if (!deviceToolSucceeded(during)) throw new Error('Overlay test status command failed');
        if (overlayStatusIsActive(during)) break;
        if (Date.now() >= deadline) break;
        await new Promise((resolve) => setTimeout(resolve, 250));
      } while (true);
      if (!overlayStatusIsActive(during)) {
        throw new Error('Overlay test did not observe standalone mode with a live :27078 listener');
      }
      if (holdMs > 0) await new Promise((resolve) => setTimeout(resolve, holdMs));
    } catch (caught) {
      error = String(caught.message || caught);
    } finally {
      try {
        released = await deviceOverlayAt(endpoint, 'stop');
        if (!deviceToolSucceeded(released)) error = error || 'Overlay release command failed';
      } catch (caught) {
        error = error || String(caught.message || caught);
      }
    }
    return {
      ok: !error && deviceToolSucceeded(released),
      operation: 'overlay_test',
      hold_ms: holdMs,
      lease_seconds: leaseSeconds,
      before_feed: beforeFeed,
      before,
      reconcile,
      started,
      during,
      released,
      ...(error ? { error } : {}),
    };
  }

  async function deviceMembridgeStatus() {
    const command = `printf '%s\\n' '--- productctl ---'; `
      + `${config.deviceProductctl} status 2>&1 || true; `
      + `printf '%s\\n' '--- listeners ---'; `
      + `ss -ltn 2>/dev/null | grep -E '(:27443|:5322|:27078)' || true`;
    return deviceShell(command, 15000);
  }

  async function deviceMembridgeReconcile() {
    return deviceMembridgeReconcileAt(await resolveEndpoint());
  }

  /* ---------------- firewall hook ---------------- */

  async function applyFirewallHook() {
    if (!config.firewallHook) {
      state.firewallHookResult = { configured: false };
      return state.firewallHookResult;
    }
    if (!fs.existsSync(config.firewallHook)) {
      state.firewallHookResult = { configured: true, ok: false, reason: 'hook file not found' };
      logError(`firewall hook missing: ${config.firewallHook}`);
      return state.firewallHookResult;
    }
    const env = {
      ...process.env,
      ZCR521_FIREWALL_PHASE: 'apply',
      ZCR521_FIREWALL_LISTEN_ADDRESS: config.host,
      ZCR521_FIREWALL_LISTEN_PORT: String(config.listenPort),
      ZCR521_FIREWALL_ALLOW: config.allow.text,
      ZCR521_FIREWALL_TOKEN_REQUIRED: config.token ? '1' : '0',
    };
    const isPs1 = config.firewallHook.toLowerCase().endsWith('.ps1');
    const file = isPs1 ? pwsh : config.firewallHook;
    const args = isPs1 ? ['-NoLogo', '-NoProfile', '-NonInteractive', '-File', config.firewallHook] : [];
    try {
      const result = await execFileAsync(file, args, {
        windowsHide: true,
        timeout: config.firewallHookTimeoutMs,
        maxBuffer: 256 * 1024,
        env,
      });
      const output = `${result.stdout || ''}`.trim();
      state.firewallHookResult = { configured: true, ok: true, output: output.slice(0, 500) };
      log(`firewall hook applied: ${output.slice(0, 300) || '(no output)'}`);
    } catch (error) {
      const detail = `${error.stdout || ''}\n${error.stderr || ''}`.trim();
      state.firewallHookResult = { configured: true, ok: false, reason: `${error.message || error}` };
      logError(
        'firewall hook failed (bridge continues; host firewall is not enforced by this bridge): '
        + `${error.message || error} ${detail.slice(-300)}`,
      );
    }
    return state.firewallHookResult;
  }
  /* ---------------- HTTP surface ---------------- */

  // Loopback operators and token holders get the full view. Any other
  // allowlisted peer gets liveness only, so the bridge does not publish the
  // phone address, the local source address, or peer metrics to the LAN.
  function healthPayload(full) {
    const now = Date.now();
    const endpoint = state.cachedEndpoint;
    const common = {
      schema: 2,
      ok: true,
      mode: config.transportMode,
      transport: endpoint?.transport ?? null,
      endpoint_age_ms: state.cachedAt > 0 ? Math.max(0, now - state.cachedAt) : null,
      cache_remaining_ms: state.cachedUntil > 0 ? Math.max(0, state.cachedUntil - now) : 0,
      token_required: Boolean(config.token),
      gateway_ready: true,
      link_state: state.linkState,
      last_transition_at: state.lastTransitionAt,
      last_link_error: state.lastLinkError,
      last_recovery: state.lastRecovery,
    };
    if (!full) return common;
    return {
      ...common,
      transport_legs: transportLegs(),
      usb_fallback_enabled: config.usbFallbackEnabled,
      ...(endpoint?.health || {}),
      resolver_in_flight: Boolean(state.resolving),
      repair_in_flight: Boolean(state.repairInFlight),
      last_resolve_ms: state.lastResolveMs,
      last_lan_resolve_ms: state.lastLanResolveMs,
      allow: { explicit: config.allow.explicit, entries: config.allow.text },
      listen: { address: config.host, port: config.listenPort },
      firewall_hook: state.firewallHookResult,
      fixtures: config.fixtures,
      metrics: { ...state.metrics },
    };
  }

  function health(res, full) {
    resolveEndpoint().then(() => {
      const body = JSON.stringify(healthPayload(full));
      res.writeHead(200, {
        'content-type': 'application/json',
        'content-length': Buffer.byteLength(body),
        'cache-control': 'no-store',
      });
      res.end(body);
    }).catch((error) => {
      // The gateway itself is healthy even when no device leg is currently
      // reachable. Keep healthz green so Codex and service monitors do not
      // restart the local listener during a normal Wi-Fi/USB transition.
      const payload = healthPayload(full);
      payload.device_link_ok = false;
      payload.error = String(error.message || error);
      sendJson(res, 200, payload);
    });
  }

  const gatewayTools = [
    {
      name: 'gateway_status',
      description: 'Return gateway and current device-link state without requiring the device to be online.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'gateway_probe',
      description: 'Probe the configured transport legs and refresh the selected device endpoint.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'gateway_recover',
      description: 'Clear stale endpoint state, rediscover the device, and run SoftAP recovery when applicable.',
      inputSchema: {
        type: 'object',
        properties: { repair: { type: 'boolean', default: true } },
        additionalProperties: false,
      },
    },
    {
      name: 'stack_status',
      description: 'Return unified Feed, MemBridge, Overlay, and gateway state.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'feed_status',
      description: 'Inspect the local Feed process without starting it.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'feed_start',
      description: 'Start the existing L3 Feed launcher and put Overlay into Feed-coupled mode.',
      inputSchema: {
        type: 'object',
        properties: {
          duration: { type: 'integer', minimum: 1 },
          lanHost: { type: 'string' },
          transport: { type: 'string', enum: ['softap', 'lan'] },
        },
        additionalProperties: false,
      },
    },
    {
      name: 'feed_stop',
      description: 'Stop locally running Feed processes matching the configured Feed pattern.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'membridge_status',
      description: 'Inspect the device MemBridge data-plane services and listeners.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'membridge_reconcile',
      description: 'Re-apply the saved device LAN MemBridge configuration when present.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'overlay_status',
      description: 'Inspect Overlay mode, watchdog, transport contract, and listener state.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
    {
      name: 'overlay_start',
      description: 'Start Overlay with an explicit persistent lifecycle mode. Default is Feed-coupled; use overlay_test for one-shot standalone testing.',
      inputSchema: {
        type: 'object',
        properties: { mode: { type: 'string', enum: ['standalone', 'coupled'], default: 'coupled' } },
        additionalProperties: false,
      },
    },
    {
      name: 'overlay_test',
      description: 'Run a one-shot standalone Overlay test and always release Overlay before returning.',
      inputSchema: {
        type: 'object',
        properties: { hold_ms: { type: 'integer', minimum: 0, maximum: 30000, default: 500 } },
        additionalProperties: false,
      },
    },
    {
      name: 'overlay_stop',
      description: 'Stop Overlay and set its explicit mode to disabled.',
      inputSchema: { type: 'object', properties: {}, additionalProperties: false },
    },
  ];

  async function unifiedStackStatus() {
    const feed = await getFeedStatus();
    const response = {
      ok: true,
      gateway: healthPayload(true),
      feed,
      membridge: null,
      overlay: null,
    };
    try {
      response.membridge = unwrapDeviceTool(await deviceMembridgeStatus());
      response.overlay = unwrapDeviceTool(await deviceOverlay('status'));
    } catch (error) {
      response.ok = false;
      response.device_error = String(error.message || error);
    }
    return response;
  }

  async function callGatewayTool(name, args = {}) {
    if (name === 'gateway_status') return { ok: true, ...healthPayload(true) };
    if (name === 'gateway_probe') {
      await maintenanceTick();
      return { ok: state.linkState === 'ready', ...healthPayload(true) };
    }
    if (name === 'gateway_recover') return recoverLink({ repair: args.repair !== false });
    if (name === 'stack_status') return unifiedStackStatus();
    if (name === 'feed_status') return getFeedStatus();
    if (name === 'feed_start') return startFeed(args);
    if (name === 'feed_stop') return stopFeed();
    if (name === 'membridge_status') return {
      ok: true,
      ...(await deviceMembridgeStatus()),
    };
    if (name === 'membridge_reconcile') return {
      ok: true,
      ...(await deviceMembridgeReconcile()),
    };
    if (name === 'overlay_status') return {
      ok: true,
      ...(await deviceOverlay('status')),
    };
    if (name === 'overlay_start') {
      const mode = String(args.mode || 'coupled').toLowerCase();
      if (!['standalone', 'coupled'].includes(mode)) throw new Error(`invalid overlay mode: ${mode}`);
      const reconcile = await deviceMembridgeReconcile();
      return { ok: true, mode, persistent: true, reconcile, ...(await deviceOverlay(mode)) };
    }
    if (name === 'overlay_test') return overlayTest(args);
    if (name === 'overlay_stop') return { ok: true, ...(await deviceOverlay('stop')) };
    throw new Error(`unknown gateway tool: ${name}`);
  }

  async function handleGatewayMcp(req, res) {
    let parsed;
    try {
      const raw = await readRequestBody(req, config.gatewayBodyMaxBytes);
      parsed = JSON.parse(raw || '{}');
    } catch (error) {
      sendJson(res, 400, jsonRpcError(null, -32700, `invalid JSON-RPC request: ${error.message || error}`));
      return true;
    }
    const requests = Array.isArray(parsed) ? parsed : [parsed];
    const responses = [];
    for (const message of requests) {
      const id = Object.prototype.hasOwnProperty.call(message || {}, 'id') ? message.id : null;
      const method = message?.method;
      if (method === 'notifications/initialized' || method === 'notifications/cancelled') continue;
      if (method === 'ping') {
        if (id !== null) responses.push(jsonRpcResult(id, {}));
        continue;
      }
      if (method === 'initialize') {
        responses.push(jsonRpcResult(id, {
          protocolVersion: message.params?.protocolVersion || '2025-03-26',
          capabilities: { tools: { listChanged: false } },
          serverInfo: { name: 'zcr521-mcp-gateway', version: '1.0.0' },
          instructions: 'Gateway stays available while the device link is offline; use gateway_recover or gateway_probe.',
        }));
        continue;
      }
      if (method === 'tools/list') {
        responses.push(jsonRpcResult(id, { tools: gatewayTools }));
        continue;
      }
      if (method === 'tools/call') {
        try {
          const result = await callGatewayTool(message.params?.name, message.params?.arguments || {});
          responses.push(jsonRpcResult(id, {
            content: [{ type: 'text', text: JSON.stringify(result) }],
            structuredContent: result,
            isError: result.ok === false,
          }));
        } catch (error) {
          responses.push(jsonRpcResult(id, {
            content: [{ type: 'text', text: String(error.message || error) }],
            isError: true,
          }));
        }
        continue;
      }
      if (id !== null) responses.push(jsonRpcError(id, -32601, `method not found: ${method || '(missing)'}`));
    }
    if (responses.length === 0) {
      res.writeHead(202, { 'cache-control': 'no-store' });
      res.end();
    } else {
      sendJson(res, 200, Array.isArray(parsed) ? responses : responses[0], { 'mcp-session-id': `gateway-${process.pid}` });
    }
    return true;
  }

  // Client SIDs stay stable across device session expiry. The initial device SID
  // is used as the visible SID for compatibility with existing SDK clients.
  const mcpSessions = new Map();
  const mcpSessionTtlMs = 30 * 60 * 1000;
  const mcpSessionMax = 256;
  const mcpResponseMaxBytes = 1024 * 1024;

  function getMcpSession(sid) {
    const entry = mcpSessions.get(sid);
    if (!entry) return null;
    if (Date.now() - entry.touchedAt > mcpSessionTtlMs && !entry.recovering) {
      mcpSessions.delete(sid);
      return null;
    }
    entry.touchedAt = Date.now();
    return entry;
  }

  function rememberMcpSession(sid, initBody) {
    if (!sid || typeof sid !== 'string') return;
    const now = Date.now();
    for (const [key, entry] of mcpSessions) {
      if (now - entry.touchedAt > mcpSessionTtlMs && !entry.recovering) mcpSessions.delete(key);
    }
    if (!mcpSessions.has(sid) && mcpSessions.size >= mcpSessionMax) {
      const oldest = [...mcpSessions].filter(([, entry]) => !entry.recovering)
        .sort((a, b) => a[1].touchedAt - b[1].touchedAt)[0];
      if (oldest) mcpSessions.delete(oldest[0]);
      else return;
    }
    const entry = { upstreamSid: sid, initBody, touchedAt: now, recovering: null,
      retryAfter: 0, recoveryError: null, deleted: false };
    mcpSessions.set(sid, entry);
    return entry;
  }

  function bootstrapDshSession(sid, headers) {
    const existing = getMcpSession(sid);
    if (existing) return existing;
    const version = headers['mcp-protocol-version'];
    if (typeof version !== 'string' || !/^[0-9]{4}-[0-9]{2}-[0-9]{2}$/.test(version)) return null;
    // Verified DSH 0.1.5-rc.2 contract: empty client capabilities. Only opt-in
    // requests with a proven expired-session response may use this bootstrap.
    const initBody = Buffer.from(JSON.stringify({ jsonrpc: '2.0', id: crypto.randomUUID(),
      method: 'initialize', params: { protocolVersion: version, capabilities: {},
        clientInfo: { name: 'dsh-mcp-client', version: '0.0.1' } } }));
    const entry = rememberMcpSession(sid, initBody);
    if (entry) state.metrics.mcpOrphanRecoveries += 1;
    return entry;
  }

  function mcpExpired(status, body) {
    if (status !== 404) return false;
    const text = body.toString('utf8');
    if (/^\s*session not found\s*$/i.test(text)) return true;
    try {
      const parsed = JSON.parse(text);
      if (parsed?.jsonrpc === '2.0' && Object.hasOwn(parsed, 'id')) return false;
      return /^\s*session not found\s*$/i.test(String(parsed?.error?.message ?? parsed?.error ?? parsed?.message ?? ''));
    } catch { return false; }
  }

  function mcpHeaders(headers, sid, body) {
    const copy = { ...headers };
    delete copy['mcp-session-id'];
    if (sid) copy['mcp-session-id'] = sid;
    copy['content-length'] = body.length;
    return copy;
  }

  function responseHeaders(headers, stableSid = null, body = null) {
    const copy = {};
    for (const [name, value] of Object.entries(headers)) {
      if (!hopByHop.has(name.toLowerCase())) copy[name] = value;
    }
    if (stableSid) copy['mcp-session-id'] = stableSid;
    if (body !== null) {
      delete copy['transfer-encoding'];
      copy['content-length'] = body.length;
    }
    return copy;
  }

  // Internal handshake responses are bounded. Ordinary successful SSE responses
  // remain streamed and are never collected into memory.
  function internalMcpPost(endpoint, path, headers, body, expectedId = undefined) {
    return postMcpHandshake({ endpoint, path, headers: mcpHeaders(headers, headers['mcp-session-id'], body),
      body, expectedId, agent: upstreamAgent, maxBytes: mcpResponseMaxBytes });
  }

  async function recoverMcpSession(entry, endpoint, path, currentHeaders) {
    if (entry.recovering) return entry.recovering;
    if (entry.deleted) throw new Error('MCP session was explicitly deleted');
    if (Date.now() < entry.retryAfter) throw entry.recoveryError;
    state.metrics.mcpRecoveryAttempts += 1;
    const pending = (async () => {
      const initHeaders = { ...currentHeaders, host: endpoint.host + ':' + endpoint.port,
        accept: 'application/json, text/event-stream', 'content-type': 'application/json', 'accept-encoding': 'identity' };
      if (initHeaders.origin) initHeaders.origin = 'http://' + endpoint.host + ':' + endpoint.port;
      delete initHeaders['mcp-session-id'];
      delete initHeaders['mcp-protocol-version'];
      delete initHeaders['last-event-id'];
      const request = JSON.parse(entry.initBody.toString('utf8'));
      const init = await internalMcpPost(endpoint, path, initHeaders, entry.initBody, request.id);
      const newSid = init.headers['mcp-session-id'];
      if (init.status < 200 || init.status >= 300 || !newSid || typeof newSid !== 'string') {
        throw new Error(`MCP reinitialize failed: HTTP ${init.status} or missing session ID`);
      }
      let initialized;
      try {
        const result = init.rpc?.result;
        if (init.rpc?.error || !result || typeof result.protocolVersion !== 'string'
            || !result.capabilities || !result.serverInfo) throw new Error('MCP reinitialize returned an invalid or error result');
        const expectedVersion = currentHeaders['mcp-protocol-version'];
        if (expectedVersion && result.protocolVersion !== expectedVersion) throw new Error('MCP protocol changed; client must reinitialize');
        initHeaders['mcp-protocol-version'] = result.protocolVersion;
        initialized = await internalMcpPost(endpoint, path,
          { ...initHeaders, 'mcp-session-id': newSid },
          Buffer.from('{"jsonrpc":"2.0","method":"notifications/initialized"}'));
        if (initialized.status !== 202) throw new Error(`MCP initialized notification: HTTP ${initialized.status}`);
      } catch (error) {
        const cleanup = http.request({ host: endpoint.host, port: endpoint.port, path, method: 'DELETE',
          headers: mcpHeaders(initHeaders, newSid, Buffer.alloc(0)), agent: upstreamAgent }, (r) => r.resume());
        const deadline = setTimeout(() => cleanup.destroy(), 3000);
        deadline.unref();
        cleanup.on('close', () => clearTimeout(deadline)).on('error', () => {}).end();
        throw error;
      }
      entry.upstreamSid = newSid;
      entry.touchedAt = Date.now();
      state.metrics.mcpRecoverySuccesses += 1;
    })();
    entry.recovering = pending;
    try { await pending; } catch (error) {
      state.metrics.mcpRecoveryFailures += 1;
      entry.recoveryError = error;
      entry.retryAfter = Date.now() + 1000;
      throw error;
    } finally { entry.recovering = null; }
  }

  async function proxy(req, res, { tokenOk }) {
    let endpoint;
    try {
      endpoint = await resolveEndpoint();
    } catch (error) {
      req.resume();
      sendError(res, 503, `ZCR521 transport unavailable: ${error.message || error}`);
      return;
    }

    const headers = {};
    const dshCompatible = req.headers['x-zcr521-client'] === 'dsh';
    for (const [name, value] of Object.entries(req.headers)) {
      const lower = name.toLowerCase();
      if (hopByHop.has(lower)) continue;
      if (lower === 'x-zcr521-bridge-token') continue;
      if (lower === 'x-zcr521-client') continue;
      if (lower === 'authorization' && config.token && tokenOk) continue;
      headers[lower] = value;
    }
    headers.host = `${endpoint.host}:${endpoint.port}`;
    if (headers.origin) headers.origin = `http://${endpoint.host}:${endpoint.port}`;

    let body;
    try {
      body = await new Promise((resolve, reject) => {
        const chunks = [];
        let size = 0;
        req.on('data', (chunk) => {
          size += chunk.length;
          if (size > config.mcpBodyMaxBytes) {
            reject(new Error(`MCP request exceeds ${config.mcpBodyMaxBytes} bytes`));
            req.destroy();
          } else chunks.push(chunk);
        });
        req.on('end', () => resolve(Buffer.concat(chunks)));
        req.on('aborted', () => reject(new Error('request aborted')));
        req.on('error', reject);
      });
    } catch (error) {
      if (!res.destroyed) sendError(res, 413, String(error.message || error));
      return;
    }
    let isInitialize = false;
    let isInitializedNotification = false;
    try { isInitializedNotification = JSON.parse(body.toString('utf8'))?.method === 'notifications/initialized'; } catch {}
    if (req.method === 'POST' && !headers['mcp-session-id']) {
      try {
        const message = JSON.parse(body.toString('utf8'));
        isInitialize = !Array.isArray(message) && message?.method === 'initialize';
      } catch { /* pass malformed requests upstream untouched */ }
    }
    const visibleSid = typeof headers['mcp-session-id'] === 'string' ? headers['mcp-session-id'] : null;
    let entry = visibleSid ? getMcpSession(visibleSid) : null;
    if (entry?.recovering) {
      try { await entry.recovering; } catch { /* original request will receive upstream error */ }
    }

    const sendBuffered = (status, upstreamHeaders, buffered, stableSid = null) => {
      if (!res.destroyed && !res.headersSent) {
        res.writeHead(status, responseHeaders(upstreamHeaders, stableSid, buffered));
        res.end(buffered);
      }
    };
    const onProxyError = (error) => {
      if (isTransientProxyError(error)) state.metrics.transientProxyErrors += 1;
      else {
        state.metrics.proxyErrors += 1;
        state.cachedEndpoint = null;
        state.cachedAt = 0;
        state.cachedUntil = 0;
        state.resolveFailureUntil = 0;
        state.resolveFailure = null;
      }
      if (!res.headersSent && !res.destroyed) sendError(res, 503, `${endpoint.transport} proxy error: ${error.message}`);
      else res.destroy(error);
    };
    const issue = (sid, canRecover) => {
      if (res.destroyed || req.aborted) return;
      if (entry?.deleted) { sendError(res, 404, 'MCP session was explicitly deleted'); return; }
      const upstream = http.request({
        host: endpoint.host, port: endpoint.port, method: req.method, path: req.url || '/mcp',
        headers: mcpHeaders(headers, sid, body), agent: upstreamAgent,
      }, (upstreamRes) => {
        if (res.destroyed) { upstreamRes.destroy(); return; }
        const status = upstreamRes.statusCode || 502;
        upstreamRes.on('error', onProxyError);
        if (isInitialize && status >= 200 && status < 300) {
          const newSid = upstreamRes.headers['mcp-session-id'];
          if (typeof newSid === 'string') rememberMcpSession(newSid, body);
        }
        if (req.method === 'DELETE' && entry && ((status >= 200 && status < 300) || status === 404)) {
          entry.deleted = true;
          mcpSessions.delete(visibleSid);
        }
        if (status !== 404 || !canRecover || !visibleSid || (!entry && !dshCompatible)
            || (req.method !== 'POST' && req.method !== 'GET')) {
          res.writeHead(status, responseHeaders(upstreamRes.headers, entry ? visibleSid : null));
          upstreamRes.pipe(res);
          return;
        }
        const chunks = [];
        let size = 0;
        let passthrough = false;
        const errorTimer = setTimeout(() => upstreamRes.destroy(new Error('MCP expiry response timeout')), 10000);
        errorTimer.unref();
        upstreamRes.once('close', () => clearTimeout(errorTimer));
        upstreamRes.on('data', (chunk) => {
          if (passthrough) { if (!res.write(chunk)) upstreamRes.pause(); return; }
          size += chunk.length;
          if (size > mcpResponseMaxBytes) {
            passthrough = true;
            res.writeHead(status, responseHeaders(upstreamRes.headers, entry ? visibleSid : null));
            for (const part of chunks) res.write(part);
            chunks.length = 0;
            if (!res.write(chunk)) upstreamRes.pause();
            return;
          }
          chunks.push(chunk);
        });
        res.on('drain', () => upstreamRes.resume());
        upstreamRes.on('end', () => {
          clearTimeout(errorTimer);
          if (passthrough) { res.end(); return; }
          const errorBody = Buffer.concat(chunks);
          if (!mcpExpired(status, errorBody)) {
            sendBuffered(status, upstreamRes.headers, errorBody, visibleSid);
            return;
          }
          void (async () => {
            try {
              if (res.destroyed || req.aborted) return;
              if (!entry && dshCompatible) entry = bootstrapDshSession(visibleSid, headers);
              if (!entry) { sendBuffered(status, upstreamRes.headers, errorBody); return; }
              // A peer may have completed recovery while this request was in flight.
              if (entry.upstreamSid === sid) await recoverMcpSession(entry, endpoint, req.url || '/mcp', headers);
              else if (entry.recovering) await entry.recovering;
              if (res.destroyed || req.aborted) return;
              if (entry.deleted) { sendError(res, 404, 'MCP session was explicitly deleted'); return; }
              if (isInitializedNotification) {
                sendBuffered(202, { 'cache-control': 'no-store' }, Buffer.alloc(0), visibleSid);
                return;
              }
              // A Last-Event-ID from a dead server session cannot resume a new one.
              delete headers['last-event-id'];
              state.metrics.mcpRecoveryReplays += 1;
              issue(entry.upstreamSid, false);
            } catch (error) {
              // An MCP negotiation failure is not evidence of a stale LAN/SoftAP route.
              // Keep the healthy endpoint and the entry's bounded failure cooldown.
              if (!res.headersSent && !res.destroyed) sendError(res, 503, 'MCP session recovery failed: ' + error.message);
              else if (!res.destroyed) res.destroy(error);
            }
          })();
        });
      });
      upstream.setTimeout(0);
      upstream.on('error', onProxyError);
      req.on('aborted', () => upstream.destroy());
      res.on('close', () => upstream.destroy());
      upstream.end(body);
    };
    issue(entry?.upstreamSid || visibleSid, true);
  }

  const server = http.createServer(async (req, res) => {
    const peer = req.socket.remoteAddress || '';
    if (!isPeerAllowed(peer, config.allow.entries)) {
      state.metrics.deniedRequests += 1;
      if (!state.deniedPeers.has(peer) && state.deniedPeers.size < 64) {
        state.deniedPeers.add(peer);
        logError(`denied ${req.method} ${req.url} from ${peer || '(unknown)'}: not in ZCR521_BRIDGE_ALLOW (${config.allow.text})`);
      }
      sendError(res, 403, 'peer address is not allowlisted for this bridge');
      return;
    }
    const tokenOk = config.token ? tokenMatches(extractRequestToken(req.headers), config.token) : false;
    const fullHealth = isLoopbackAddress(peer) || tokenOk;
    if (req.url === '/healthz') {
      health(res, fullHealth);
      return;
    }
    const route = (req.url || '').split('?')[0];
    if (config.token && !tokenOk &&
        (route === '/gateway/status' || route === '/gateway/recover' || route === config.gatewayMcpPath)) {
      state.metrics.tokenRejections += 1;
      sendError(res, 401, 'missing or invalid bridge token (X-ZCR521-Bridge-Token or Authorization: Bearer)');
      return;
    }
    if (route === '/gateway/status') {
      sendJson(res, 200, healthPayload(fullHealth));
      return;
    }
    if (route === '/gateway/recover') {
      if (req.method !== 'POST') {
        sendError(res, 405, 'POST required');
        return;
      }
      try {
        const raw = await readRequestBody(req, config.gatewayBodyMaxBytes);
        const args = raw.trim() ? JSON.parse(raw) : {};
        const result = await recoverLink({ repair: args.repair !== false });
        sendJson(res, result.ok ? 200 : 503, result, result.ok ? {} : { 'retry-after': '3' });
      } catch (error) {
        sendJson(res, 400, { ok: false, error: String(error.message || error) });
      }
      return;
    }
    if (route === config.gatewayMcpPath) {
      if (req.method !== 'POST') {
        sendError(res, 405, 'POST required');
        return;
      }
      await handleGatewayMcp(req, res);
      return;
    }
    // Exact /mcp only: a prefix match would forward arbitrary sub-paths such as
    // /mcpx to the phone for no benefit.
    if ((req.url || '').split('?')[0] === '/mcp') {
      if (config.token && !tokenOk) {
        state.metrics.tokenRejections += 1;
        sendError(res, 401, 'missing or invalid bridge token (X-ZCR521-Bridge-Token or Authorization: Bearer)');
        return;
      }
      void proxy(req, res, { tokenOk });
      return;
    }
    sendError(res, 404, `Use /mcp, ${config.gatewayMcpPath}, /gateway/status, or /healthz`);
  });

  // MCP is a long-lived control channel. Disable the generic request timer
  // so a streamed request is not cut by Node, while keeping malformed-header
  // protection bounded and reusing sockets to the device.
  server.requestTimeout = 0;
  server.keepAliveTimeout = 5000;
  server.headersTimeout = 10000;

  /* ---------------- maintenance ---------------- */

  async function maintenanceTick() {
    if (state.maintenanceInFlight) return state.maintenanceInFlight;
    state.maintenanceInFlight = (async () => {
      try {
        // Keep the last verified endpoint hot. Discovery is refreshed on cache
        // expiry or a real probe/proxy failure, not on every maintenance tick.
        const endpoint = await resolveEndpoint();
        const endpointKey = `${endpoint.transport}:${endpoint.target}`;
        if (endpointKey !== state.loggedEndpoint || state.loggedUnavailable) {
          log(`${endpoint.transport} ready: ${endpoint.target}`);
        }
        state.loggedEndpoint = endpointKey;
        state.loggedUnavailable = false;
        // SoftAP-only: the repair helper rebuilds the SoftAP peer/runtime/commit
        // set, which has no meaning for a LAN or USB endpoint.
        if (endpoint.transport === 'softap') {
          await repairMembridge(endpoint, 'periodic-probe');
        }
      } catch (error) {
        if (!state.loggedUnavailable) {
          logError(`transport unavailable: ${error.message || error}`);
        }
        state.loggedEndpoint = null;
        state.loggedUnavailable = true;
      } finally {
        state.maintenanceInFlight = null;
      }
    })();
    return state.maintenanceInFlight;
  }

  let monitor = null;

  async function start() {
    await applyFirewallHook();
    await new Promise((resolve, reject) => {
      const onError = (error) => {
        server.off('listening', onListening);
        reject(error);
      };
      const onListening = () => {
        server.off('error', onError);
        resolve();
      };
      server.once('error', onError);
      server.once('listening', onListening);
      server.listen(config.listenPort, config.host);
    });
    log(
      `listening on http://${config.host}:${config.listenPort}/mcp mode=${config.transportMode}`
      + ` SSID=${config.ssid}${config.lanHost ? ` LAN_HOST=${config.lanHost}` : ''}`
      + ` allow=${config.allow.text}${config.allow.explicit ? '' : ' (loopback default)'}`
      + ` token=${config.token ? 'required' : 'off'}`,
    );
    if (!config.hostIsLoopback) {
      log(`WARNING: bound to non-loopback ${config.host}; only allowlisted peers can reach this listener`);
    }
    if (config.fixtures.length > 0) {
      log(`WARNING: fixture mode active: ${config.fixtures.join(' ')}`);
    }
    monitor = setInterval(() => { void maintenanceTick(); }, config.maintenanceMs);
    monitor.unref();
    void maintenanceTick();
    return true;
  }

  async function stop() {
    if (monitor) {
      clearInterval(monitor);
      monitor = null;
    }
    upstreamAgent.destroy();
    await new Promise((resolve) => {
      server.close(() => resolve());
      // A long-lived MCP stream or an idle keep-alive socket would otherwise
      // hold the listener open indefinitely and block a restart on this port.
      if (typeof server.closeAllConnections === 'function') server.closeAllConnections();
    });
  }

  server.on('error', (error) => {
    state.listenError = error;
    logError(`server error: ${error.message}`);
  });

  return {
    config,
    state,
    server,
    start,
    stop,
    resolveEndpoint,
    refreshEndpoint,
    maintenanceTick,
    applyFirewallHook,
    healthPayload,
    probePhone,
    recoverLink,
    log,
    logError,
    upstreamAgent,
  };
}
/* ------------------------------------------------------------------ *
 * Entry point
 * ------------------------------------------------------------------ */

const isMainModule = (() => {
  const entry = process.argv[1];
  if (!entry) return false;
  try {
    return path.resolve(entry) === path.resolve(modulePath);
  } catch {
    return false;
  }
})();

if (isMainModule) {
  let bridge = null;
  try {
    bridge = createBridge(loadConfig(process.env));
  } catch (error) {
    console.error(`${LOG_PREFIX} configuration error: ${error.message || error}`);
    process.exitCode = 1;
  }
  if (bridge) {
    const shutdown = () => {
      void bridge.stop().then(() => process.exit(0)).catch(() => process.exit(0));
    };
    process.on('SIGINT', shutdown);
    process.on('SIGTERM', shutdown);
    bridge.start().catch((error) => {
      console.error(`${LOG_PREFIX} startup failed: ${error.message || error}`);
      process.exitCode = 1;
    });
  }
}

export {
  AUTO_LEGS,
  TRANSPORT_MODES,
  createBridge,
  extractRequestToken,
  findAdb,
  isLoopbackAddress,
  isPeerAllowed,
  isPrivateIpv4,
  loadConfig,
  parseAllowEntry,
  parseAllowList,
  peerIdentity,
  probeTcp,
  tokenMatches,
};
