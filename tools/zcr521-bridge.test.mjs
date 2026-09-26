// Offline tests for the ZCR521 bridge transport layer.
//
// Every transport leg is driven by a fixture file, so no PowerShell resolver,
// no adb invocation, and no device connection happens here. The only real
// network activity is loopback: the bridge listener and a stub upstream.

import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  AUTO_LEGS,
  TRANSPORT_MODES,
  createBridge,
  extractRequestToken,
  findAdb,
  isLoopbackAddress,
  isPeerAllowed,
  isPrivateIpv4,
  loadConfig,
  parseAllowList,
  peerIdentity,
  probeTcp,
  tokenMatches,
} from './zcr521-softap-bridge.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const fixtureDir = path.join(here, 'fixtures', 'zcr521-bridge');
const fx = (name) => path.join(fixtureDir, name);

function bridgeEnv(overrides = {}) {
  return {
    ZCR521_TRANSPORT: 'lan',
    ZCR521_LAN_HOST: '192.168.1.23',
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-ok.json'),
    ZCR521_LAN_PROBE_FIXTURE: fx('probe-ok.txt'),
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-ok.json'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-single.txt'),
    ZCR521_MAINTENANCE_MS: '60000',
    ZCR521_MEMBRIDGE_REPAIR_ENABLED: '0',
    ...overrides,
  };
}

function entries(text) {
  const parsed = parseAllowList(text);
  assert.deepEqual(parsed.invalid, [], `unexpected invalid entries for ${text}`);
  return parsed.entries;
}

async function freePort() {
  const server = net.createServer();
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const { port } = server.address();
  await new Promise((resolve) => server.close(resolve));
  return port;
}

async function startStubUpstream(handler) {
  const server = http.createServer(handler);
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  return { server, port: server.address().port };
}

function stopServer(server) {
  return new Promise((resolve) => server.close(() => resolve()));
}

async function startBridge(overrides = {}, upstreamPort = null) {
  const config = loadConfig(bridgeEnv({
    ZCR521_BRIDGE_PORT: String(await freePort()),
    ...overrides,
  }));
  const bridge = createBridge(config);
  // Seeding before start() matters: the first maintenance tick resolves the fixture
  // endpoint, so a seed applied after start() would be overwritten by that refresh.
  if (upstreamPort !== null) seedEndpoint(bridge, upstreamPort);
  await bridge.start();
  return {
    bridge,
    config,
    port: bridge.server.address().port,
    url: (suffix) => `http://127.0.0.1:${bridge.server.address().port}${suffix}`,
  };
}

/* ------------------------------------------------------------------ *
 * Configuration
 * ------------------------------------------------------------------ */

test('transport modes: softap, lan, usb, auto are accepted', () => {
  assert.deepEqual(TRANSPORT_MODES, ['softap', 'lan', 'usb', 'auto']);
  assert.deepEqual(AUTO_LEGS, ['softap', 'lan', 'usb']);
  for (const mode of TRANSPORT_MODES) {
    const config = loadConfig(bridgeEnv({ ZCR521_TRANSPORT: mode }));
    assert.equal(config.transportMode, mode);
  }
});

test('unknown transport is rejected', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'wifi' })),
    /Invalid ZCR521_TRANSPORT: wifi; expected softap, lan, usb, or auto/);
});

test('lan mode without ZCR521_LAN_HOST fails closed at configuration time', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'lan', ZCR521_LAN_HOST: '' })),
    /ZCR521_LAN_HOST is required when ZCR521_TRANSPORT=lan/);
});

test('lan host and source must be private unicast IPv4', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_LAN_HOST: '8.8.8.8' })),
    /ZCR521_LAN_HOST must be a private unicast IPv4 address/);
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_LAN_SOURCE: '127.0.0.1' })),
    /ZCR521_LAN_SOURCE must be a private unicast IPv4 address/);
  const config = loadConfig(bridgeEnv({ ZCR521_LAN_SOURCE: '192.168.1.6' }));
  assert.equal(config.lanSource, '192.168.1.6');
});

test('non-loopback bind without an allowlist is rejected', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_BRIDGE_HOST: '192.168.1.6' })),
    /is not loopback; set ZCR521_BRIDGE_ALLOW/);
  const config = loadConfig(bridgeEnv({
    ZCR521_BRIDGE_HOST: '192.168.1.6',
    ZCR521_BRIDGE_ALLOW: '192.168.1.0/24',
  }));
  assert.equal(config.allow.explicit, true);
  assert.equal(config.hostIsLoopback, false);
});

test('loopback bind defaults to a loopback-only allowlist', () => {
  const config = loadConfig(bridgeEnv());
  assert.equal(config.hostIsLoopback, true);
  assert.equal(config.allow.explicit, false);
  assert.equal(config.allow.text, '127.0.0.0/8,::1/128');
});

test('invalid allowlist entries are rejected', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_BRIDGE_ALLOW: '192.168.1.0/24,nonsense' })),
    /ZCR521_BRIDGE_ALLOW contains invalid entries: nonsense/);
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_BRIDGE_ALLOW: '192.168.1.0/33' })),
    /contains invalid entries/);
});

test('port validation still rejects out-of-range and colliding ports', () => {
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_BRIDGE_PORT: '70000' })), /ports must be integers/);
  assert.throws(() => loadConfig(bridgeEnv({ ZCR521_USB_FORWARD_PORT: '5323' })),
    /ZCR521_USB_FORWARD_PORT must differ from ZCR521_BRIDGE_PORT/);
});

test('fixture usage is recorded for the startup warning', () => {
  const config = loadConfig(bridgeEnv());
  assert.equal(config.fixtures.length, 4);
  const clean = loadConfig({});
  assert.deepEqual(clean.fixtures, []);
});

/* ------------------------------------------------------------------ *
 * Allowlist and token primitives
 * ------------------------------------------------------------------ */

test('loopback forms are recognised, including IPv4-mapped IPv6', () => {
  assert.equal(isLoopbackAddress('127.0.0.1'), true);
  assert.equal(isLoopbackAddress('127.9.9.9'), true);
  assert.equal(isLoopbackAddress('::1'), true);
  assert.equal(isLoopbackAddress('::ffff:127.0.0.1'), true);
  assert.equal(isLoopbackAddress('192.168.1.6'), false);
  assert.equal(isLoopbackAddress('::ffff:192.168.1.6'), false);
  assert.equal(isLoopbackAddress('garbage'), false);
});

test('peer identity collapses IPv4-mapped addresses and strips zone ids', () => {
  assert.deepEqual(peerIdentity('::ffff:192.168.1.6'), { family: 4, bits: 32, value: 0xc0a80106n });
  assert.deepEqual(peerIdentity('fe80::1%21'), { family: 6, bits: 128, value: 0xfe800000000000000000000000000001n });
  assert.equal(peerIdentity('not-an-address'), null);
});

test('allowlist matching covers exact, CIDR, wildcard, and family isolation', () => {
  const loopback = entries('127.0.0.0/8,::1/128');
  assert.equal(isPeerAllowed('127.0.0.1', loopback), true);
  assert.equal(isPeerAllowed('::ffff:127.0.0.1', loopback), true);
  assert.equal(isPeerAllowed('::1', loopback), true);
  assert.equal(isPeerAllowed('192.168.1.6', loopback), false);

  const subnet = entries('192.168.1.0/24');
  assert.equal(isPeerAllowed('192.168.1.23', subnet), true);
  assert.equal(isPeerAllowed('192.168.1.255', subnet), true);
  assert.equal(isPeerAllowed('192.168.2.23', subnet), false);
  assert.equal(isPeerAllowed('::ffff:192.168.1.23', subnet), true);

  const host = entries('192.168.1.6/32');
  assert.equal(isPeerAllowed('192.168.1.6', host), true);
  assert.equal(isPeerAllowed('192.168.1.7', host), false);

  const any = entries('*');
  assert.equal(isPeerAllowed('10.0.0.9', any), true);
  assert.equal(isPeerAllowed('2001:db8::1', any), true);

  const v6 = entries('2001:db8::/32');
  assert.equal(isPeerAllowed('2001:db8::1', v6), true);
  assert.equal(isPeerAllowed('2001:db9::1', v6), false);
  assert.equal(isPeerAllowed('192.168.1.6', v6), false);
  assert.equal(isPeerAllowed('garbage', v6), false);
});

test('allowlist parsing reports invalid entries instead of silently dropping them', () => {
  const parsed = parseAllowList('192.168.1.0/24, 10.0.0.1 nonsense 192.168.1.0/33');
  assert.equal(parsed.entries.length, 2);
  assert.deepEqual(parsed.invalid, ['nonsense', '192.168.1.0/33']);
});

test('private IPv4 classification is unchanged', () => {
  for (const good of ['10.0.0.1', '172.16.0.1', '172.31.255.254', '192.168.1.6']) {
    assert.equal(isPrivateIpv4(good), true, good);
  }
  for (const bad of ['127.0.0.1', '8.8.8.8', '172.32.0.1', '169.254.1.1', 'nonsense']) {
    assert.equal(isPrivateIpv4(bad), false, bad);
  }
});

test('bridge token comparison and extraction', () => {
  assert.equal(tokenMatches('s3cret', 's3cret'), true);
  assert.equal(tokenMatches('s3cre', 's3cret'), false);
  assert.equal(tokenMatches('', 's3cret'), false);
  assert.equal(tokenMatches('s3cret', ''), false);

  assert.equal(extractRequestToken({ 'x-zcr521-bridge-token': 'abc' }), 'abc');
  assert.equal(extractRequestToken({ authorization: 'Bearer abc' }), 'abc');
  assert.equal(extractRequestToken({ authorization: 'bearer  abc ' }), 'abc');
  assert.equal(extractRequestToken({ authorization: 'Basic abc' }), '');
  assert.equal(extractRequestToken({}), '');
  assert.equal(extractRequestToken(undefined), '');
});
/* ------------------------------------------------------------------ *
 * Transport resolution (fixture-driven, no device, no resolver spawn)
 * ------------------------------------------------------------------ */

test('probeTcp reports a live and a dead endpoint on loopback', async () => {
  const stub = await startStubUpstream((req, res) => res.end('ok'));
  const live = await probeTcp('127.0.0.1', stub.port, 1500);
  assert.equal(live.ok, true);
  await stopServer(stub.server);
  const dead = await probeTcp('127.0.0.1', stub.port, 1500);
  assert.equal(dead.ok, false);
  assert.ok(dead.error, 'a failed probe must carry an error');
});

test('auto prefers softap when the softap resolver succeeds', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'auto' })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'softap');
  assert.equal(endpoint.host, '192.168.43.1');
  assert.equal(endpoint.source, '192.168.43.100');
  assert.equal(bridge.state.metrics.softapResolverSpawns, 1);
  assert.equal(bridge.state.metrics.lanResolverSpawns, 0);
});

test('auto falls through softap -> lan when the hotspot is gone', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
  })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'lan');
  assert.equal(endpoint.host, '192.168.1.23');
  assert.equal(endpoint.source, '192.168.1.6');
  assert.equal(endpoint.health.on_link, true);
  assert.equal(endpoint.health.ifindex, 21);
  assert.equal(bridge.state.metrics.lanResolverSpawns, 1);
});

test('auto falls through lan -> usb when the LAN endpoint does not answer', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_LAN_PROBE_FIXTURE: fx('probe-refused.txt'),
  })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'usb-adb');
  assert.equal(bridge.state.metrics.lanProbeFailures, 1);
});

test('auto reports every failed leg when nothing is available', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-fail.json'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-unauthorized.txt'),
  })));
  await assert.rejects(() => bridge.resolveEndpoint(), (error) => {
    assert.match(error.message, /SoftAP: SoftAP discovery requires exactly one connected Wi-Fi adapter/);
    assert.match(error.message, /LAN: LAN route proof failed/);
    assert.match(error.message, /USB ADB: No authorized USB ADB device found/);
    return true;
  });
});

test('auto without ZCR521_LAN_HOST skips the LAN leg and still reports it', async () => {
  const withUsb = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_LAN_HOST: '',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
  })));
  const endpoint = await withUsb.resolveEndpoint();
  assert.equal(endpoint.transport, 'usb-adb');
  assert.equal(withUsb.state.metrics.lanResolverSpawns, 0);

  const withoutUsb = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_LAN_HOST: '',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-unauthorized.txt'),
  })));
  await assert.rejects(() => withoutUsb.resolveEndpoint(), /LAN: ZCR521_LAN_HOST is not set/);
});

test('softap mode never attempts the LAN or USB leg', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'softap' })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'softap');
  assert.equal(bridge.state.metrics.lanResolverSpawns, 0);
  assert.equal(bridge.state.metrics.lanProbeFailures, 0);
});

test('lan mode never attempts the softap resolver', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'lan' })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'lan');
  assert.equal(bridge.state.metrics.softapResolverSpawns, 0);
});

test('usb mode is the explicit development fallback', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'usb' })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'usb-adb');
  assert.equal(endpoint.host, '127.0.0.1');
  assert.equal(endpoint.health.device, '479dd1a7');
  assert.equal(endpoint.health.localPort, 5324);
});

test('usb mode refuses an ambiguous device set without ZCR521_ADB_SERIAL', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'usb',
    ZCR521_ADB_FIXTURE: fx('adb-devices-multi.txt'),
  })));
  await assert.rejects(() => bridge.resolveEndpoint(), /Multiple USB ADB devices found; set ZCR521_ADB_SERIAL/);
});

test('usb mode honours ZCR521_ADB_SERIAL and rejects a missing serial', async () => {
  const chosen = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'usb',
    ZCR521_ADB_FIXTURE: fx('adb-devices-multi.txt'),
    ZCR521_ADB_SERIAL: 'ABC123XYZ',
  })));
  const endpoint = await chosen.resolveEndpoint();
  assert.equal(endpoint.health.device, 'ABC123XYZ');

  const missing = createBridge(loadConfig(bridgeEnv({
    ZCR521_TRANSPORT: 'usb',
    ZCR521_ADB_FIXTURE: fx('adb-devices-multi.txt'),
    ZCR521_ADB_SERIAL: 'NOPE',
  })));
  await assert.rejects(() => missing.resolveEndpoint(), /ADB device NOPE is not connected or authorized/);
});

test('lan resolver output is validated before it is trusted', async () => {
  const badHost = createBridge(loadConfig(bridgeEnv({ ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-bad-host.json') })));
  await assert.rejects(() => badHost.resolveEndpoint(), /LAN resolver returned no private host/);

  const wrongTransport = createBridge(loadConfig(bridgeEnv({ ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-wrong-transport.json') })));
  await assert.rejects(() => wrongTransport.resolveEndpoint(), /LAN resolver returned no private host/);
});

test('lan reachability probe failure blocks the LAN endpoint', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_LAN_PROBE_FIXTURE: fx('probe-refused.txt') })));
  await assert.rejects(() => bridge.resolveEndpoint(),
    /reachability probe 192\.168\.1\.23:5322 failed: connect ECONNREFUSED 192\.168\.1\.23:5322/);
  assert.equal(bridge.state.metrics.lanProbeFailures, 1);
});

test('lan reachability probe can be disabled explicitly', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_LAN_PROBE_ENABLED: '0',
    ZCR521_LAN_PROBE_FIXTURE: fx('probe-refused.txt'),
  })));
  const endpoint = await bridge.resolveEndpoint();
  assert.equal(endpoint.transport, 'lan');
});

test('resolver output that is not JSON fails loudly', async () => {
  const notJson = path.join(fixtureDir, 'not-json.tmp');
  fs.writeFileSync(notJson, 'this is not json');
  try {
    const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_LAN_DISCOVERY_FIXTURE: notJson })));
    await assert.rejects(() => bridge.resolveEndpoint(), /returned non-JSON output/);
  } finally {
    fs.rmSync(notJson, { force: true });
  }
});

test('a resolved endpoint is cached and served without re-resolving', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv()));
  await bridge.resolveEndpoint();
  await bridge.resolveEndpoint();
  await bridge.resolveEndpoint();
  assert.equal(bridge.state.metrics.lanResolverSpawns, 1, 'cache must suppress repeat resolver spawns');
});
/* ------------------------------------------------------------------ *
 * HTTP surface: allowlist, token, health, proxy
 * ------------------------------------------------------------------ */

function seedEndpoint(bridge, upstreamPort) {
  bridge.state.cachedEndpoint = {
    transport: 'lan',
    host: '127.0.0.1',
    source: '192.168.1.6',
    port: upstreamPort,
    target: `127.0.0.1:${upstreamPort}`,
    health: { lan_host: '127.0.0.1', source: '192.168.1.6', port: upstreamPort },
  };
  bridge.state.cachedAt = Date.now();
  bridge.state.cachedUntil = Date.now() + 600000;
}

test('/healthz serves the full view to a loopback peer under the default allowlist', async () => {
  const { bridge, url } = await startBridge();
  try {
    const response = await fetch(url('/healthz'));
    assert.equal(response.status, 200);
    const body = await response.json();
    assert.equal(body.ok, true);
    assert.equal(body.schema, 2);
    assert.equal(body.mode, 'lan');
    assert.equal(body.transport, 'lan');
    assert.equal(body.lan_host, '192.168.1.23');
    assert.ok(body.metrics, 'loopback health carries metrics');
    assert.equal(body.allow.explicit, false);
    assert.equal(body.token_required, false);
    assert.deepEqual(body.listen, { address: '127.0.0.1', port: bridge.server.address().port });
  } finally {
    await bridge.stop();
  }
});

test('a peer outside ZCR521_BRIDGE_ALLOW is refused on every path', async () => {
  const { bridge, url } = await startBridge({ ZCR521_BRIDGE_ALLOW: '192.168.1.0/24' });
  try {
    for (const target of ['/healthz', '/mcp', '/anything']) {
      const response = await fetch(url(target));
      assert.equal(response.status, 403, `${target} must be refused`);
      const body = await response.json();
      assert.match(body.error, /not allowlisted/);
    }
    assert.equal(bridge.state.metrics.deniedRequests, 3);
  } finally {
    await bridge.stop();
  }
});

test('an allowlisted loopback CIDR still admits loopback', async () => {
  const { bridge, url } = await startBridge({ ZCR521_BRIDGE_ALLOW: '127.0.0.0/8,192.168.1.0/24' });
  try {
    const response = await fetch(url('/healthz'));
    assert.equal(response.status, 200);
    const body = await response.json();
    assert.equal(body.allow.explicit, true);
  } finally {
    await bridge.stop();
  }
});

test('unknown paths are 404 and not proxied', async () => {
  const { bridge, url } = await startBridge();
  try {
    const response = await fetch(url('/nope'));
    assert.equal(response.status, 404);
  } finally {
    await bridge.stop();
  }
});

test('a configured bridge token gates /mcp and never reaches the upstream', async () => {
  const seen = [];
  const stub = await startStubUpstream((req, res) => {
    seen.push({
      authorization: req.headers.authorization ?? null,
      bridgeToken: req.headers['x-zcr521-bridge-token'] ?? null,
      host: req.headers.host,
      method: req.method,
    });
    res.writeHead(200, { 'content-type': 'application/json' });
    res.end('{"jsonrpc":"2.0","result":"ok"}');
  });
  const { bridge, url } = await startBridge({ ZCR521_BRIDGE_TOKEN: 'unit-test-token' }, stub.port);
  try {
    const denied = await fetch(url('/mcp'), { method: 'POST', body: '{}' });
    assert.equal(denied.status, 401);
    assert.match((await denied.json()).error, /missing or invalid bridge token/);

    const wrong = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { 'x-zcr521-bridge-token': 'not-the-token' },
      body: '{}',
    });
    assert.equal(wrong.status, 401);

    const viaHeader = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { 'x-zcr521-bridge-token': 'unit-test-token', 'content-type': 'application/json' },
      body: '{"jsonrpc":"2.0"}',
    });
    assert.equal(viaHeader.status, 200);
    assert.equal((await viaHeader.json()).result, 'ok');

    const viaBearer = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { authorization: 'Bearer unit-test-token' },
      body: '{}',
    });
    assert.equal(viaBearer.status, 200);

    assert.equal(seen.length, 2);
    for (const request of seen) {
      assert.equal(request.bridgeToken, null, 'bridge token header must be stripped before proxying');
      assert.equal(request.authorization, null, 'a matched Authorization header must be consumed by the bridge');
      assert.equal(request.host, `127.0.0.1:${stub.port}`, 'upstream host header must be rewritten to the endpoint');
      assert.equal(request.method, 'POST');
    }
    assert.equal(bridge.state.metrics.tokenRejections, 2);
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('without a token, Authorization is passed through untouched', async () => {
  const seen = [];
  const stub = await startStubUpstream((req, res) => {
    seen.push({ authorization: req.headers.authorization ?? null });
    res.end('{}');
  });
  const { bridge, url } = await startBridge({}, stub.port);
  try {
    const response = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { authorization: 'Bearer upstream-credential' },
      body: '{}',
    });
    assert.equal(response.status, 200);
    assert.equal(seen.length, 1);
    assert.equal(seen[0].authorization, 'Bearer upstream-credential');
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('a token holder gets the full health view while an anonymous peer does not', async () => {
  const stub = await startStubUpstream((req, res) => res.end('{}'));
  const { bridge, url } = await startBridge({ ZCR521_BRIDGE_TOKEN: 'unit-test-token' }, stub.port);
  try {
    const anonymous = await (await fetch(url('/healthz'))).json();
    assert.equal(anonymous.ok, true);
    assert.ok(anonymous.metrics, 'loopback is trusted regardless of the token');

    const bridgeWithoutLoopbackTrust = createBridge(loadConfig(bridgeEnv()));
    await bridgeWithoutLoopbackTrust.resolveEndpoint();
    const full = bridgeWithoutLoopbackTrust.healthPayload(true);
    const reduced = bridgeWithoutLoopbackTrust.healthPayload(false);
    assert.ok(full.metrics);
    assert.equal(full.lan_host, '192.168.1.23');
    assert.equal(reduced.metrics, undefined, 'reduced view must not publish metrics');
    assert.equal(reduced.lan_host, undefined, 'reduced view must not publish the phone address');
    assert.equal(reduced.transport, 'lan');
    assert.equal(reduced.token_required, bridgeWithoutLoopbackTrust.config.token.length > 0);
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('an unreachable upstream surfaces as 503 from the proxy', async () => {
  const deadPort = await freePort();
  const { bridge, url } = await startBridge({}, deadPort);
  try {
    const response = await fetch(url('/mcp'), { method: 'POST', body: '{}' });
    assert.equal(response.status, 503);
    assert.match((await response.json()).error, /lan proxy error/);
  } finally {
    await bridge.stop();
  }
});

/* ------------------------------------------------------------------ *
 * Firewall hook
 * ------------------------------------------------------------------ */

test('no firewall hook is a no-op', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv()));
  const result = await bridge.applyFirewallHook();
  assert.deepEqual(result, { configured: false });
});

test('the firewall hook receives the listener and allowlist in its environment', async () => {
  const out = path.join(os.tmpdir(), `zcr521-hook-${process.pid}-${Date.now()}.json`);
  const previous = process.env.ZCR521_TEST_HOOK_OUT;
  process.env.ZCR521_TEST_HOOK_OUT = out;
  try {
    const bridge = createBridge(loadConfig(bridgeEnv({
      ZCR521_FIREWALL_HOOK: fx('firewall-hook-ok.ps1'),
      ZCR521_BRIDGE_ALLOW: '127.0.0.0/8,192.168.1.0/24',
      ZCR521_BRIDGE_HOST: '192.168.1.6',
      ZCR521_BRIDGE_TOKEN: 'unit-test-token',
    })));
    const result = await bridge.applyFirewallHook();
    assert.equal(result.ok, true, `hook must succeed: ${result.reason || ''}`);
    const record = JSON.parse(fs.readFileSync(out, 'utf8'));
    assert.equal(record.phase, 'apply');
    assert.equal(record.listenAddress, '192.168.1.6');
    assert.equal(record.listenPort, '5323');
    assert.equal(record.allow, '127.0.0.0/8,192.168.1.0/24');
    assert.equal(record.tokenRequired, '1');
  } finally {
    if (previous === undefined) delete process.env.ZCR521_TEST_HOOK_OUT;
    else process.env.ZCR521_TEST_HOOK_OUT = previous;
    fs.rmSync(out, { force: true });
  }
});

test('a failing firewall hook is reported but does not stop the listener', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_FIREWALL_HOOK: fx('firewall-hook-fail.ps1') })));
  const result = await bridge.applyFirewallHook();
  assert.equal(result.configured, true);
  assert.equal(result.ok, false);

  const { bridge: live, url } = await startBridge({ ZCR521_FIREWALL_HOOK: fx('firewall-hook-fail.ps1') });
  try {
    const response = await fetch(url('/healthz'));
    assert.equal(response.status, 200);
    assert.equal(live.state.firewallHookResult.ok, false);
  } finally {
    await live.stop();
  }
});

test('a missing firewall hook file is reported without stopping the listener', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_FIREWALL_HOOK: path.join(fixtureDir, 'does-not-exist.ps1'),
  })));
  const result = await bridge.applyFirewallHook();
  assert.equal(result.ok, false);
  assert.match(result.reason, /hook file not found/);
});

/* ------------------------------------------------------------------ *
 * Startup failure handling
 * ------------------------------------------------------------------ */

test('start fails cleanly when the listen port is already taken', async () => {
  const port = await freePort();
  const blocker = http.createServer(() => {});
  await new Promise((resolve) => blocker.listen(port, '127.0.0.1', resolve));
  try {
    const bridge = createBridge(loadConfig(bridgeEnv({ ZCR521_BRIDGE_PORT: String(port) })));
    await assert.rejects(() => bridge.start(), /EADDRINUSE/);
  } finally {
    await stopServer(blocker);
  }
});

test('ZCR521_ADB is honoured and reaches the USB resolver', () => {
  const configured = loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'usb', ZCR521_ADB: process.execPath }));
  assert.equal(configured.adbPath, process.execPath);
  assert.equal(findAdb({ ZCR521_ADB: configured.adbPath }), process.execPath);

  const stale = 'D:\\does\\not\\exist\\adb.exe';
  assert.notEqual(findAdb({ ZCR521_ADB: stale }), stale, 'a missing override must fall back, not be used blindly');

  const defaulted = loadConfig(bridgeEnv({ ZCR521_TRANSPORT: 'usb' }));
  assert.equal(defaulted.adbPath, '', 'no override means the resolver default is used');
});

test('a resolver that exits non-zero still surfaces its JSON reason', async () => {
  const bridge = createBridge(loadConfig(bridgeEnv({
    ZCR521_LAN_DISCOVERY_FIXTURE: '',
    ZCR521_LAN_RESOLVER: fx('resolver-fails-with-json.ps1'),
  })));
  await assert.rejects(() => bridge.resolveEndpoint(), (error) => {
    assert.match(error.message, /fixture resolver refused: no on-link prefix for the target/);
    assert.doesNotMatch(error.message, /Command failed/, 'the resolver verdict must not be replaced by the exec error text');
    return true;
  });
});

test('/mcp is matched exactly; sibling paths are not proxied', async () => {
  const stub = await startStubUpstream((req, res) => res.end('{}'));
  const { bridge, url } = await startBridge({}, stub.port);
  try {
    for (const target of ['/mcpx', '/mcp/extra', '/mcp-admin']) {
      const response = await fetch(url(target));
      assert.equal(response.status, 404, `${target} must not be proxied`);
    }
    const exact = await fetch(url('/mcp'), { method: 'POST', body: '{}' });
    assert.equal(exact.status, 200, '/mcp itself must still be routed');
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('stop() releases the port even with a live keep-alive connection', async () => {
  const { bridge, port } = await startBridge();
  const socket = net.connect(port, '127.0.0.1');
  await new Promise((resolve, reject) => {
    socket.once('connect', resolve);
    socket.once('error', reject);
  });
  socket.write('GET /healthz HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n');
  await new Promise((resolve) => setTimeout(resolve, 200));

  const started = Date.now();
  await bridge.stop();
  const elapsed = Date.now() - started;
  socket.destroy();
  assert.ok(elapsed < 3000, `stop() must not wait for an idle keep-alive socket (took ${elapsed} ms)`);

  const reuse = net.createServer();
  await new Promise((resolve, reject) => {
    reuse.once('error', reject);
    reuse.listen(port, '127.0.0.1', resolve);
  });
  await new Promise((resolve) => reuse.close(resolve));
});

test('expired MCP sessions are recovered with a stable client SID and one replay', async () => {
  const seen = { initialize: 0, initialized: 0, calls: [] };
  const stub = await startStubUpstream((req, res) => {
    const sid = req.headers['mcp-session-id'] ?? null;
    const chunks = [];
    req.on('data', (chunk) => chunks.push(chunk));
    req.on('end', () => {
      let message = {};
      try { message = JSON.parse(Buffer.concat(chunks).toString('utf8')); } catch { /* upstream rejects below */ }
      if (message.method === 'initialize') {
        seen.initialize += 1;
        const deviceSid = seen.initialize === 1 ? 'device-1' : 'device-2';
        res.writeHead(200, { 'content-type': 'application/json', 'mcp-session-id': deviceSid });
        res.end(JSON.stringify({ jsonrpc: '2.0', id: message.id, result: { protocolVersion: '2025-03-26', capabilities: {}, serverInfo: { name: 'fixture', version: '1' } } }));
        return;
      }
      if (message.method === 'notifications/initialized') {
        seen.initialized += 1;
        assert.equal(sid, 'device-2');
        res.writeHead(202);
        res.end();
        return;
      }
      if (message.method === 'tools/call') {
        seen.calls.push(sid);
        if (sid === 'device-1') {
          res.writeHead(404, { 'content-type': 'text/plain' });
          res.end('session not found');
          return;
        }
        res.writeHead(200, { 'content-type': 'application/json' });
        res.end(JSON.stringify({ jsonrpc: '2.0', id: message.id, result: { content: [{ type: 'text', text: 'replayed' }] } }));
        return;
      }
      res.writeHead(404, { 'content-type': 'text/plain' });
      res.end('not found');
    });
  });
  const { bridge, url } = await startBridge({}, stub.port);
  try {
    const initialize = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { accept: 'application/json, text/event-stream', 'content-type': 'application/json' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: {
        protocolVersion: '2025-03-26', capabilities: {}, clientInfo: { name: 'test', version: '1' },
      } }),
    });
    assert.equal(initialize.status, 200);
    assert.equal(initialize.headers.get('mcp-session-id'), 'device-1');
    const call = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { accept: 'application/json, text/event-stream', 'content-type': 'application/json', 'mcp-session-id': 'device-1' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 2, method: 'tools/call', params: { name: 'fixture' } }),
    });
    assert.equal(call.status, 200);
    assert.equal(call.headers.get('mcp-session-id'), 'device-1');
    assert.equal((await call.json()).result.content[0].text, 'replayed');
    assert.deepEqual(seen.calls, ['device-1', 'device-2']);
    assert.equal(seen.initialize, 2);
    assert.equal(seen.initialized, 1);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
    assert.equal(bridge.state.metrics.mcpRecoverySuccesses, 1);
    assert.equal(bridge.state.metrics.mcpRecoveryFailures, 0);
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('arbitrary MCP 404 responses are not retried as session recovery', async () => {
  let initializeCount = 0;
  let requestCount = 0;
  const stub = await startStubUpstream((req, res) => {
    requestCount += 1;
    const chunks = [];
    req.on('data', (chunk) => chunks.push(chunk));
    req.on('end', () => {
      let message = {};
      try { message = JSON.parse(Buffer.concat(chunks).toString('utf8')); } catch { /* no-op */ }
      if (message.method === 'initialize') {
        initializeCount += 1;
        res.writeHead(200, { 'content-type': 'application/json', 'mcp-session-id': 'device-arbitrary' });
        res.end(JSON.stringify({ jsonrpc: '2.0', id: message.id, result: {} }));
        return;
      }
      res.writeHead(404, { 'content-type': 'text/plain' });
      res.end('route not found');
    });
  });
  const { bridge, url } = await startBridge({}, stub.port);
  try {
    const init = await fetch(url('/mcp'), { method: 'POST', body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: {} }) });
    assert.equal(init.status, 200);
    const response = await fetch(url('/mcp'), {
      method: 'POST', headers: { 'mcp-session-id': 'device-arbitrary' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 2, method: 'not-a-route', params: {} }),
    });
    assert.equal(response.status, 404);
    assert.equal(await response.text(), 'route not found');
    assert.equal(initializeCount, 1);
    assert.equal(requestCount, 2);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 0);
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('concurrent requests on one stale MCP session share a single recovery handshake', async () => {
  const seen = { initialize: 0, initialized: 0, calls: [] };
  const stub = await startStubUpstream((req, res) => {
    const sid = req.headers['mcp-session-id'] ?? null;
    const chunks = [];
    req.on('data', (chunk) => chunks.push(chunk));
    req.on('end', async () => {
      let message = {};
      try { message = JSON.parse(Buffer.concat(chunks).toString('utf8')); } catch { /* no-op */ }
      if (message.method === 'initialize') {
        seen.initialize += 1;
        const deviceSid = seen.initialize === 1 ? 'device-concurrent-1' : 'device-concurrent-2';
        if (seen.initialize === 2) await new Promise((resolve) => setTimeout(resolve, 40));
        res.writeHead(200, { 'content-type': 'application/json', 'mcp-session-id': deviceSid });
        res.end(JSON.stringify({ jsonrpc: '2.0', id: message.id, result: { protocolVersion: '2025-03-26', capabilities: {}, serverInfo: { name: 'fixture', version: '1' } } }));
      } else if (message.method === 'notifications/initialized') {
        seen.initialized += 1;
        res.writeHead(202);
        res.end();
      } else if (message.method === 'tools/call') {
        seen.calls.push(sid);
        if (sid === 'device-concurrent-1') {
          res.writeHead(404, { 'content-type': 'text/plain' });
          res.end('session not found');
        } else {
          res.writeHead(200, { 'content-type': 'application/json' });
          res.end(JSON.stringify({ jsonrpc: '2.0', id: message.id, result: { ok: true } }));
        }
      } else {
        res.writeHead(404);
        res.end('not found');
      }
    });
  });
  const { bridge, url } = await startBridge({}, stub.port);
  try {
    const init = await fetch(url('/mcp'), { method: 'POST', body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: {} }) });
    assert.equal(init.status, 200);
    const headers = { 'mcp-session-id': 'device-concurrent-1', 'content-type': 'application/json' };
    const [one, two] = await Promise.all([
      fetch(url('/mcp'), { method: 'POST', headers, body: JSON.stringify({ jsonrpc: '2.0', id: 2, method: 'tools/call' }) }),
      fetch(url('/mcp'), { method: 'POST', headers, body: JSON.stringify({ jsonrpc: '2.0', id: 3, method: 'tools/call' }) }),
    ]);
    assert.equal(one.status, 200);
    assert.equal(two.status, 200);
    assert.equal(seen.initialize, 2);
    assert.equal(seen.initialized, 1);
    assert.deepEqual(seen.calls.sort(), ['device-concurrent-1', 'device-concurrent-1', 'device-concurrent-2', 'device-concurrent-2']);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
  } finally {
    await bridge.stop();
    await stopServer(stub.server);
  }
});

test('gateway MCP remains usable while root MCP fails closed with every device leg offline', async () => {
  const { bridge, url } = await startBridge({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-fail.json'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-unauthorized.txt'),
    // Legacy deployments may still export this variable. It must not route
    // the device namespace to the gateway namespace anymore.
    ZCR521_GATEWAY_FALLBACK_ENABLED: '1',
  });
  try {
    const init = await fetch(url('/mcp-gateway'), {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: {} }),
    });
    assert.equal(init.status, 200);
    const initBody = await init.json();
    assert.equal(initBody.result.serverInfo.name, 'zcr521-mcp-gateway');

    const gatewayList = await fetch(url('/mcp-gateway'), {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 2, method: 'tools/list', params: {} }),
    });
    assert.equal(gatewayList.status, 200);
    const gatewayListBody = await gatewayList.json();
    assert.deepEqual(gatewayListBody.result.tools.map((tool) => tool.name), [
      'gateway_status', 'gateway_probe', 'gateway_recover',
      'stack_status', 'feed_status', 'feed_start', 'feed_stop',
      'membridge_status', 'membridge_reconcile',
      'overlay_status', 'overlay_start', 'overlay_test', 'overlay_stop',
    ]);

    const root = await fetch(url('/mcp'), {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ jsonrpc: '2.0', id: 3, method: 'tools/list', params: {} }),
    });
    assert.equal(root.status, 503);
    const rootBody = await root.text();
    assert.match(rootBody, /ZCR521 transport unavailable/);
    assert.doesNotMatch(rootBody, /gateway_status|zcr521-mcp-gateway/);
  } finally {
    await bridge.stop();
  }
});

test('gateway status is available without forcing a device probe', async () => {
  const { bridge, url } = await startBridge({
    ZCR521_TRANSPORT: 'auto',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-fail.json'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-unauthorized.txt'),
  });
  try {
    const response = await fetch(url('/gateway/status'));
    assert.equal(response.status, 200);
    const body = await response.json();
    assert.equal(body.gateway_ready, true);
    assert.equal(body.schema, 2);
  } finally {
    await bridge.stop();
  }
});
